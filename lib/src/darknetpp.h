#ifndef DARKNETPP_H
#define DARKNETPP_H

#include "app_state.h"

#include <darknet.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#define cimg_use_jpeg
#include <CImg.h>

#define BIRD_CLASS 14      // 14 = bird in COCO

struct object_detection
{
    std::string name;
    float prob = 0.0f;
    bool bird = false;
    // darknet box, normalized to the frame: center (x, y) and size (w, h) in [0, 1]
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

struct detection_result
{
    bool bird = false;
    // bird hits at any confidence, plus other classes above the log threshold, best first
    std::vector<object_detection> objects;

    std::string summary() const
    {
        if(objects.empty())
        {
            return "nothing";
        }

        std::ostringstream out;
        out << std::fixed << std::setprecision(2);

        for(std::size_t i = 0; i < objects.size(); ++i)
        {
            if(i > 0)
            {
                out << ", ";
            }
            out << objects[i].name << ' ' << objects[i].prob;
        }

        return out.str();
    }
};

class darknetpp
{
public:
    darknetpp()
    {
        // model files are loaded once, via paths relative to the repo root
        for(const char* file : {"cfg/coco.data", "cfg/yolov3-tiny.cfg", "data/yolov3-tiny.weights"})
        {
            if(!std::filesystem::exists(file))
            {
                throw std::runtime_error(std::string("cannot find darknet model file: ") + file);
            }
        }

        m_net = load_network_custom(
            const_cast<char*>("cfg/yolov3-tiny.cfg"),
            const_cast<char*>("data/yolov3-tiny.weights"),
            0, 1);

        if(!m_net || m_net->n <= 0)
        {
            throw std::runtime_error("cannot load darknet network");
        }

        m_class_count = m_net->layers[m_net->n - 1].classes;
        if(m_class_count <= BIRD_CLASS)
        {
            throw std::runtime_error("network does not provide the bird class");
        }

        // class names (data/coco.names) are only used for logging
        m_metadata = get_metadata(const_cast<char*>("cfg/coco.data"));
        if(!m_metadata.names || m_metadata.classes < m_class_count)
        {
            throw std::runtime_error("cannot load darknet class names");
        }
    }

    ~darknetpp()
    {
        if(m_net)
        {
            free_network_ptr(m_net);
        }

        if(m_metadata.names)
        {
            free_ptrs(reinterpret_cast<void**>(m_metadata.names), m_metadata.classes);
        }
    }

    darknetpp(const darknetpp&) = delete;
    darknetpp& operator=(const darknetpp&) = delete;

    // thresholds are driven from the GUI, which runs on another thread
    void set_thresholds(float bird_threshold, float log_threshold)
    {
        m_bird_thresh.store(bird_threshold);
        m_log_thresh.store(log_threshold);
    }

    detection_result detect( const std::uint8_t* img, int w, int h )
    {
        cimg_library::CImg<std::uint8_t> image(img,static_cast<std::uint32_t>(w),static_cast<std::uint32_t>(h),1,3,false);
        return detect(image);
    }

    detection_result detect( const std::string& filename )
    {
        cimg_library::CImg<std::uint8_t> image(filename.c_str());
        return detect(image);
    }

private:
    detection_result detect( cimg_library::CImg<std::uint8_t>& img )
    {
        image im = make_image(img.width(),img.height(),3);

        // http://www.cimg.eu/reference/storage.html
        // https://www.codefull.org/2014/11/cimg-does-not-store-pixels-in-the-interleaved-format/
        // CImg stores pixels planar; darknet's copy_image_from_bytes expects interleaved RGB
        img.permute_axes("cxyz");
        copy_image_from_bytes( im, reinterpret_cast<char*>(img.data()) );

        // letters the image to the network's input size internally
        network_predict_image( m_net, im );

        const float bird_thresh = m_bird_thresh.load();
        const float log_thresh = m_log_thresh.load();

        int detection_count = 0;
        detection* detections = get_network_boxes(m_net, im.w, im.h, bird_thresh, 0.5, nullptr, 1, &detection_count, 0);

        detection_result result;

        for(int i = 0; i < detection_count; ++i)
        {
            // same semantics as the old test_detector_image call: the detection
            // counts as a bird when class 14 is the most probable class
            int best_class = 0;
            for(int j = 1; j < m_class_count; ++j)
            {
                if(detections[i].prob[j] > detections[i].prob[best_class])
                {
                    best_class = j;
                }
            }

            const float prob = detections[i].prob[best_class];
            const bool is_bird = (best_class == BIRD_CLASS);
            result.bird = result.bird || is_bird;

            // bird hits are always listed; other classes only when reasonably
            // confident, otherwise the low bird threshold floods the log with noise
            if(is_bird || prob >= log_thresh)
            {
                const box& b = detections[i].bbox;
                result.objects.push_back({class_name(best_class), prob, is_bird, b.x, b.y, b.w, b.h});
            }
        }

        free_detections(detections, detection_count);
        free_image(im);

        std::sort(result.objects.begin(), result.objects.end(),
                  [](const object_detection& a, const object_detection& b) { return a.prob > b.prob; });

        return result;
    }

    const char* class_name(int index) const
    {
        return (index >= 0 && index < m_metadata.classes) ? m_metadata.names[index] : "unknown";
    }

    network* m_net = nullptr;
    int m_class_count = 0;
    metadata m_metadata{};

    std::atomic<float> m_bird_thresh{birdeos::default_bird_thresh};
    std::atomic<float> m_log_thresh{birdeos::default_log_thresh};
};

#endif
