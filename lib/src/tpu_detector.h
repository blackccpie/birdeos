#ifndef TPU_DETECTOR_H
#define TPU_DETECTOR_H

#include "app_state.h"
#include "detection.h"

#include <atomic>
#include <cstdint>
#include <string>

// YOLO inference on a Coral Edge TPU.
//
// macOS has no linkable TensorFlow Lite / libedgetpu C API (Coral only ships
// Python wheels), so the inference runs in a small Python sidecar process
// (lib/tpu/tpu_detector.py) and frames travel over pipes:
//
//   app -> sidecar:  "<w> <h> <bird_threshold> <log_threshold>\n" + planar RGB bytes
//   sidecar -> app:  "<count>\n" + count lines of "<name>\t<prob>\t<x>\t<y>\t<w>\t<h>\n"
//
// Boxes are normalized to the frame: center (x, y) and size (w, h) in [0, 1].
// Only the detection worker thread calls detect(); the sidecar keeps the model
// loaded and runs one inference per frame.
class tpu_detector : public detection_backend
{
public:
    tpu_detector(std::string python, std::string script, std::string model);
    ~tpu_detector() override;

    tpu_detector(const tpu_detector&) = delete;
    tpu_detector& operator=(const tpu_detector&) = delete;

    void set_thresholds(float bird_threshold, float log_threshold) override;

    detection_result detect(const std::uint8_t* img, int w, int h) override;
    detection_result detect(const std::string& filename) override;

private:
    std::string read_line();
    void write_all(const void* data, std::size_t size);
    detection_result parse_result(int w, int h);

    std::string m_python;
    std::string m_script;
    std::string m_model;

    int m_writer = -1;  // write end of the app -> sidecar pipe
    int m_reader = -1;  // read end of the sidecar -> app pipe
    int m_pid = -1;
    std::string m_buffer;

    std::atomic<float> m_bird_thresh{birdeos::default_bird_thresh};
    std::atomic<float> m_log_thresh{birdeos::default_log_thresh};
};

#endif
