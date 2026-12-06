#include "app_state.h"
#include "detection_worker.h"
#include "darknetpp.h"
#include "eospp.h"
#include "gui.h"
#include "log.h"

#include <filesystem>
#include <memory>
#include <stdexcept>

int main(int argc, char **argv) try
{
    if(argc > 2)
    {
        throw std::runtime_error("usage: birdeos [image.jpg]");
    }

    darknetpp darkp;

    if(argc == 2)
    {
        // single-image detection test; exit code: 0 = bird found, 1 = no bird
        const detection_result result = darkp.detect(argv[1]);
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
    detection_worker worker(darkp, *state);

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
