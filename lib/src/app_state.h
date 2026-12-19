#ifndef APP_STATE_H
#define APP_STATE_H

#include <atomic>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace birdeos
{
inline constexpr float default_bird_thresh = 0.05f; // low on purpose: a bird only has to beat the other classes
inline constexpr float default_log_thresh = 0.25f;  // other classes are only reported above this confidence
}

struct detection_event
{
    std::string time;    // timestamp, e.g. "2026-12-06 15:21:32.848"
    std::string objects; // formatted list, e.g. "bird 0.46, person 0.62"
    bool bird = false;
};

// One box of the most recent detection, drawn over the live preview.
// Coordinates are normalized to the detected frame: center (x, y), size (w, h).
struct overlay_box
{
    std::string name;
    float prob = 0.0f;
    bool bird = false;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

// Shared between the capture/UI thread and the detection worker.
// Atomics carry the live numbers; the small ring buffers carry history for the UI.
struct app_state
{
    static constexpr std::size_t max_recent = 50;
    static constexpr std::size_t max_log_lines = 300;

    // UI -> worker
    std::atomic<bool> paused{false};
    std::atomic<float> bird_threshold{birdeos::default_bird_thresh};
    std::atomic<float> log_threshold{birdeos::default_log_thresh};
    std::atomic<int> snapshot_requests{0};

    // worker -> UI
    std::atomic<int> frames_submitted{0};
    std::atomic<int> detections{0};
    std::atomic<int> birds{0};
    std::atomic<float> last_inference_ms{0.0f};

    void push_detection(detection_event event)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_recent.push_back(std::move(event));
        if(m_recent.size() > max_recent)
        {
            m_recent.pop_front();
        }
    }

    void push_log(std::string line)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_logs.push_back(std::move(line));
        if(m_logs.size() > max_log_lines)
        {
            m_logs.pop_front();
        }
    }

    std::deque<detection_event> recent_detections()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_recent;
    }

    std::deque<std::string> log_lines()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_logs;
    }

    // bounding boxes of the latest completed detection (empty when nothing was found)
    void set_overlay(std::vector<overlay_box> boxes)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_overlay = std::move(boxes);
    }

    std::vector<overlay_box> overlay()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_overlay;
    }

private:
    std::mutex m_mutex;
    std::deque<detection_event> m_recent;
    std::deque<std::string> m_logs;
    std::vector<overlay_box> m_overlay;
};

#endif
