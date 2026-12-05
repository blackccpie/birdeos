#ifndef DARKNETPP_H
#define DARKNETPP_H

#include <darknet.h>

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>

#define cimg_use_jpeg
#include <CImg.h>

#define BIRD_THRESH 0.05f
#define BIRD_CLASS 14 // 14 = bird in COCO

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
    }

    ~darknetpp()
    {
        if(m_net)
        {
            free_network_ptr(m_net);
        }
    }

    darknetpp(const darknetpp&) = delete;
    darknetpp& operator=(const darknetpp&) = delete;

    bool detect( const std::uint8_t* img, int w, int h )
    {
        cimg_library::CImg<std::uint8_t> image(img,static_cast<std::uint32_t>(w),static_cast<std::uint32_t>(h),1,3,false);
        return detect(image);
    }

    bool detect( const std::string& filename )
    {
        cimg_library::CImg<std::uint8_t> image(filename.c_str());
        return detect(image);
    }

private:
    bool detect( cimg_library::CImg<std::uint8_t>& img )
    {
        image im = make_image(img.width(),img.height(),3);

        // http://www.cimg.eu/reference/storage.html
        // https://www.codefull.org/2014/11/cimg-does-not-store-pixels-in-the-interleaved-format/
        // CImg stores pixels planar; darknet's copy_image_from_bytes expects interleaved RGB
        img.permute_axes("cxyz");
        copy_image_from_bytes( im, reinterpret_cast<char*>(img.data()) );

        // letters the image to the network's input size internally
        network_predict_image( m_net, im );

        int detection_count = 0;
        detection* detections = get_network_boxes(m_net, im.w, im.h, BIRD_THRESH, 0.5, nullptr, 1, &detection_count, 0);

        bool bird_found = false;
        for(int i = 0; i < detection_count && !bird_found; ++i)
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
            bird_found = (best_class == BIRD_CLASS);
        }

        free_detections(detections, detection_count);
        free_image(im);

        return bird_found;
    }

    network* m_net = nullptr;
    int m_class_count = 0;
};

#endif
