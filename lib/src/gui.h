#ifndef GUI_H
#define GUI_H

#include <cstdint>
#include <memory>

namespace cimg_library{ class CImgDisplay; template <typename T> class CImg; }

class gui
{
public:
    gui();
    ~gui();
    void display( const cimg_library::CImg<std::uint8_t>& image, int scale);
    bool closed() const;
private:
    std::unique_ptr<cimg_library::CImgDisplay> m_display;
};

#endif
