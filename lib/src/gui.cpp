#include "gui.h"

#ifdef WIN32
    #define cimg_display 2 //Windows-GDI
#else
    #define cimg_display 1 //X11
#endif

#include <cstdio>

#include <CImg.h>

using namespace cimg_library;

gui::gui() : m_display( std::make_unique<CImgDisplay>(640,480,"eospp") )
{}

gui::~gui()
{}

void gui::display( const CImg<std::uint8_t>& image, int scale)
{
    const int width = scale*image.width();
    const int height = scale*image.height();

    if(m_display->width() != width || m_display->height() != height)
    {
        m_display->resize(width,height);
    }

    m_display->display(image);
    m_display->wait(1);
}

bool gui::closed() const
{
    return m_display->is_closed();
}