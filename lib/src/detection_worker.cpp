#include "detection_worker.h"

#include "app_state.h"
#include "log.h"

#include <chrono>
#include <exception>
#include <iostream>
#include <string>

detection_worker::detection_worker(detection_backend& backend, app_state& state)
    : m_backend(backend)
    , m_state(state)
{
    // start the thread after every member (mutex, condition variable, mailbox)
    // is constructed; otherwise it can lock an uninitialized mutex
    m_thread = std::thread([this] { run(); });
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

    m_state.frames_submitted.fetch_add(1);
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

void detection_worker::save_snapshot(const cimg_library::CImg<std::uint8_t>& frame)
{
    const std::string path = "birds/snapshot" + std::to_string(++m_snapshot_count) + ".jpg";

    if(frame.save(path.c_str()))
    {
        birdeos::log("snapshot saved " + path);
    }
    else
    {
        birdeos::log("cannot save snapshot " + path, true);
    }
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
            if(m_state.snapshot_requests.exchange(0) > 0)
            {
                save_snapshot(frame);
            }

            if(m_state.paused.load())
            {
                continue;
            }

            m_backend.set_thresholds(m_state.bird_threshold.load(), m_state.log_threshold.load());

            const auto started = std::chrono::steady_clock::now();
            const detection_result result = m_backend.detect(frame.data(), frame.width(), frame.height());
            const auto finished = std::chrono::steady_clock::now();

            const float inference_ms = std::chrono::duration<float, std::milli>(finished - started).count();
            m_state.last_inference_ms.store(inference_ms);

            m_state.detections.fetch_add(1);
            if(result.bird)
            {
                m_state.birds.fetch_add(1);
            }

            std::vector<overlay_box> overlay;
            overlay.reserve(result.objects.size());
            for(const object_detection& object : result.objects)
            {
                overlay.push_back({object.name, object.prob, object.bird,
                                   object.x, object.y, object.w, object.h});
            }
            m_state.set_overlay(std::move(overlay));

            m_state.push_detection({birdeos::log_timestamp(), result.summary(), result.bird});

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
