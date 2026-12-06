#include "detection_worker.h"

#include "log.h"

#include <exception>
#include <iostream>
#include <string>

detection_worker::detection_worker(darknetpp& darkp)
    : m_darkp(darkp)
    , m_thread([this] { run(); })
{
}

detection_worker::~detection_worker()
{
    stop();
}

void detection_worker::submit(const std::uint8_t* img, int w, int h)
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_frame.assign(img, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1, 3);
        m_has_frame = true;
    }

    m_frame_ready.notify_one();
}

void detection_worker::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop = true;
    }

    m_frame_ready.notify_all();

    if(m_thread.joinable())
    {
        m_thread.join();
    }
}

bool detection_worker::failed() const
{
    return m_failed.load();
}

void detection_worker::run()
{
    for(;;)
    {
        cimg_library::CImg<std::uint8_t> frame;

        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_frame_ready.wait(lock, [this] { return m_has_frame || m_stop; });

            if(m_stop)
            {
                return;
            }

            frame = m_frame;
            m_has_frame = false;
        }

        try
        {
            const detection_result result = m_darkp.detect(frame.data(), frame.width(), frame.height());

            std::string message = "objects: " + result.summary() + " -> ";

            if(result.bird)
            {
                const std::string path = "birds/bird" + std::to_string(++m_bird_count) + ".jpg";
                message += "BIRD!!! saved " + path;

                if(!frame.save(path.c_str()))
                {
                    message += " (cannot write snapshot)";
                }

                birdeos::log(message);
                std::cout << "\a" << std::flush;
            }
            else
            {
                message += "NOT A BIRD!!!";
                birdeos::log(message);
            }
        }
        catch(const std::exception& e)
        {
            // keep the preview running; the app reports the failure on exit
            birdeos::log(e.what(), true);
            m_failed.store(true);
        }
    }
}
