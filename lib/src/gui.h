#ifndef GUI_H
#define GUI_H

#include <cstdint>
#include <memory>

struct app_state;

namespace cimg_library{ template <typename T> class CImg; }

// Dear ImGui window (SDL2 + OpenGL3): live preview plus detection controls.
// Must be used from the thread that owns the camera session: rendering, event
// polling and EDSDK calls all stay on the main thread.
class gui
{
public:
    explicit gui(app_state& state);
    ~gui();

    gui(const gui&) = delete;
    gui& operator=(const gui&) = delete;

    bool ok() const;

    // true once the window close button or the Quit button was used
    bool closed() const;

    // pumps events, uploads the new frame and draws one UI frame
    void render( const cimg_library::CImg<std::uint8_t>& image );

private:
    struct impl;

    void upload_frame( const cimg_library::CImg<std::uint8_t>& image );
    void draw_ui();
    void draw_preview();
    void draw_controls();

    std::unique_ptr<impl> m_impl;
};

#endif
