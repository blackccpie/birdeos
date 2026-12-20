#ifndef DETECTION_H
#define DETECTION_H

#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

struct object_detection
{
    std::string name;
    float prob = 0.0f;
    bool bird = false;
    // box, normalized to the frame: center (x, y) and size (w, h) in [0, 1]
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

// Something that can classify a frame or an image file as containing a bird.
// Detection backends are used from the detection worker thread only (except
// set_thresholds, which may be called from there too).
class detection_backend
{
public:
    virtual ~detection_backend() = default;

    virtual void set_thresholds(float bird_threshold, float log_threshold) = 0;

    // img is planar RGB (CImg storage order, see darknetpp::detect)
    virtual detection_result detect(const std::uint8_t* img, int w, int h) = 0;

    virtual detection_result detect(const std::string& filename) = 0;
};

#endif
