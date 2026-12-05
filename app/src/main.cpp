#include "darknetpp.h"
#include "eospp.h"

#include <filesystem>
#include <iostream>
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
        const bool bird = darkp.detect(argv[1]);
        std::cout << (bird ? "BIRD!!!" : "NOT A BIRD!!!") << std::endl;
        return bird ? EXIT_SUCCESS : 1;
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

    auto image_callback = [&](const std::uint8_t* p, int w, int h)
    {
        bool bird = darkp.detect(p, w, h);
        std::cout << (bird ? "BIRD!!!" : "NOT A BIRD!!!") << std::endl;

        static int bird_count = 0;
        if(bird)
        {
            std::cout << "\a";
            cimg_library::CImg<std::uint8_t> bird_image(p,static_cast<std::uint32_t>(w),static_cast<std::uint32_t>(h),1,3,false);
            bird_image.save( ("birds/bird" + std::to_string(++bird_count) + ".jpg").c_str() );
        }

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

    eos.register_image_callback( image_callback );

    if(!eos.start_live())
    {
        throw std::runtime_error("cannot run live view");
    }

    eos.stop_live();

    return EXIT_SUCCESS;
}
catch(const std::exception& e)
{
    std::cerr << e.what() << std::endl;
    return 2;
}
