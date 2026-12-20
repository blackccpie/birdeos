#ifndef DETECTION_WORKER_H
#define DETECTION_WORKER_H

#include "detection.h"

#define cimg_use_jpeg
#include <CImg.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

struct app_state;

// Runs bird detection off the capture/UI thread so the live view keeps its frame rate.
// Only the newest frame is kept: while detection is busy, intermediate frames are dropped.
// Thresholds, pause state and snapshot requests come from the GUI via app_state.
class detection_worker
{
public:
    detection_worker(detection_backend& backend, app_state& state);
    ~detection_worker();

    detection_worker(const detection_worker&) = delete;
    detection_worker& operator=(const detection_worker&) = delete;

    // non-blocking; copies the frame and wakes the worker
    void submit(const std::uint8_t* img, int w, int h);
    void stop();
    bool failed() const;

private:
    void run();
    void save_snapshot(const cimg_library::CImg<std::uint8_t>& frame);

    detection_backend& m_backend;
    app_state& m_state;

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_frame_ready;

    cimg_library::CImg<std::uint8_t> m_frame;
    bool m_has_frame = false;
    bool m_stop = false;

    std::atomic<bool> m_failed{false};
    int m_bird_count = 0;
    int m_snapshot_count = 0;
};

#endif
