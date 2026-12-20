#include "app_state.h"
#include "detection.h"
#include "detection_worker.h"
#include "darknetpp.h"
#include "eospp.h"
#include "gui.h"
#include "log.h"
#include "tpu_detector.h"

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace
{
constexpr const char* default_tpu_python = ".tpu-venv/bin/python";
constexpr const char* default_tpu_model = "models/yolov5n-int8_edgetpu_160.tflite";
constexpr const char* tpu_script = "lib/tpu/tpu_detector.py";

struct options
{
    bool use_tpu = false;
    bool backend_forced = false;
    std::string tpu_python = default_tpu_python;
    std::string tpu_model = default_tpu_model;
    std::string image;
};

std::string usage_text()
{
    return "usage: birdeos [--cpu | --tpu] [--tpu-python PATH] [--tpu-model PATH] [image.jpg]";
}

options parse_options(int argc, char** argv)
{
    options opts;

    for(int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];

        if(arg == "--cpu")
        {
            opts.use_tpu = false;
            opts.backend_forced = true;
        }
        else if(arg == "--tpu")
        {
            opts.use_tpu = true;
            opts.backend_forced = true;
        }
        else if(arg == "--tpu-python" || arg == "--tpu-model")
        {
            if(i + 1 >= argc)
            {
                throw std::runtime_error(arg + " needs a path\n" + usage_text());
            }

            (arg == "--tpu-python" ? opts.tpu_python : opts.tpu_model) = argv[++i];
            opts.use_tpu = true;
            opts.backend_forced = true;
        }
        else if(!arg.empty() && arg[0] == '-')
        {
            throw std::runtime_error("unknown option: " + arg + "\n" + usage_text());
        }
        else if(opts.image.empty())
        {
            opts.image = arg;
        }
        else
        {
            throw std::runtime_error(usage_text());
        }
    }

    if(!opts.backend_forced)
    {
        // use the TPU when its venv and model have been set up (see scripts/setup_tpu.sh)
        opts.use_tpu = ::access(opts.tpu_python.c_str(), X_OK) == 0 &&
                       std::filesystem::exists(opts.tpu_model);
    }

    return opts;
}
}

int main(int argc, char **argv) try
{
    const options opts = parse_options(argc, argv);

    std::unique_ptr<detection_backend> backend;
    if(opts.use_tpu)
    {
        backend = std::make_unique<tpu_detector>(opts.tpu_python, tpu_script, opts.tpu_model);
        birdeos::log("detection backend: Edge TPU (" + opts.tpu_model + " via " + opts.tpu_python + ")");
    }
    else
    {
        backend = std::make_unique<darknetpp>();
        birdeos::log("detection backend: darknet YOLOv3-tiny (CPU)");
    }

    if(!opts.image.empty())
    {
        // single-image detection test; exit code: 0 = bird found, 1 = no bird
        const detection_result result = backend->detect(opts.image);
        birdeos::log("objects: " + result.summary() + " -> " + (result.bird ? "BIRD!!!" : "NOT A BIRD!!!"));
        return result.bird ? EXIT_SUCCESS : 1;
    }

    // live view snapshots are saved here; it must exist before the first bird is detected
    {
        std::error_code ec;
        std::filesystem::create_directories("birds", ec);
        if(ec)
        {
            throw std::runtime_error("cannot create birds directory: " + ec.message());
        }
    }

    auto state = std::make_shared<app_state>();

    // Mirror the console log into the GUI log pane. The sink is static and outlives
    // main's locals (main is a function-try-block, so the catch runs after they are
    // destroyed), therefore it only holds a weak reference: late callbacks such as
    // EDSDK threads during shutdown must not touch a dead app_state.
    const std::weak_ptr<app_state> weak_state = state;
    birdeos::set_log_sink([weak_state](const std::string& line)
    {
        if(const auto alive = weak_state.lock())
        {
            alive->push_log(line);
        }
    });

    // declared before eos so it is destroyed after the camera session is torn down
    detection_worker worker(*backend, *state);

    auto image_callback = [&](const std::uint8_t* p, int w, int h)
    {
        // detection runs on the worker thread so the live view never waits for it
        worker.submit(p, w, h);
    };

    eospp eos;
    if(!eos.init())
    {
        throw std::runtime_error("cannot initialize EDSDK");
    }

    if(!eos.detect_camera())
    {
        throw std::runtime_error("no camera detected");
    }

    gui window(*state);
    if(!window.ok())
    {
        throw std::runtime_error("cannot create the GUI window");
    }

    eos.register_image_callback( image_callback );

    if(!eos.start_live(window))
    {
        throw std::runtime_error("cannot run live view");
    }

    worker.stop();
    eos.stop_live();

    if(worker.failed())
    {
        return 2;
    }

    return EXIT_SUCCESS;
}
catch(const std::exception& e)
{
    birdeos::log(e.what(), true);
    return 2;
}
