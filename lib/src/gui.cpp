#include "gui.h"

#include "app_state.h"
#include "log.h"

#include <SDL.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>

#ifdef __APPLE__
    #include <OpenGL/gl3.h>
#else
    #include <GL/gl.h>
#endif

#include <CImg.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <string>
#include <utility>
#include <vector>

using cimg_library::CImg;

struct gui::impl
{
    explicit impl(app_state& app) : state(app) {}

    app_state& state;

    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    bool sdl_initialized = false;
    bool imgui_initialized = false;
    bool ready = false;
    bool closed = false;
    bool show_boxes = true;

    // preview texture
    GLuint texture = 0;
    int texture_w = 0;
    int texture_h = 0;

    // capture rate, measured from the frames this class renders
    std::chrono::steady_clock::time_point capture_since = std::chrono::steady_clock::now();
    int capture_frames = 0;
    float capture_fps = 0.0f;

    // detection rate, averaged over a sliding window of the worker's counter
    std::deque<std::pair<std::chrono::steady_clock::time_point, int>> detection_samples;
    float detection_fps = 0.0f;
};

namespace
{
float seconds_since(const std::chrono::steady_clock::time_point& since)
{
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - since).count();
}
}

gui::gui(app_state& state) : m_impl(std::make_unique<impl>(state))
{
    impl& s = *m_impl;

    if(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0)
    {
        birdeos::log(std::string("cannot initialize SDL: ") + SDL_GetError(), true);
        return;
    }
    s.sdl_initialized = true;

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    s.window = SDL_CreateWindow("birdeos",
                                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                1280, 800,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);

    if(!s.window)
    {
        birdeos::log(std::string("cannot create window: ") + SDL_GetError(), true);
        return;
    }

    s.gl = SDL_GL_CreateContext(s.window);
    if(!s.gl)
    {
        birdeos::log(std::string("cannot create OpenGL context: ") + SDL_GetError(), true);
        return;
    }

    // the loop renders once per camera frame; never block on vsync
    SDL_GL_SetSwapInterval(0);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // keep the repo free of imgui.ini
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 0.0f;
    style.ChildRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;

    if(!ImGui_ImplSDL2_InitForOpenGL(s.window, s.gl))
    {
        birdeos::log("cannot initialize the ImGui SDL2 backend", true);
        return;
    }

    if(!ImGui_ImplOpenGL3_Init("#version 150"))
    {
        birdeos::log("cannot initialize the ImGui OpenGL3 backend", true);
        return;
    }

    s.imgui_initialized = true;
    s.ready = true;
}

gui::~gui()
{
    if(!m_impl)
    {
        return;
    }

    impl& s = *m_impl;

    if(s.imgui_initialized)
    {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }

    if(s.texture != 0 && s.gl)
    {
        glDeleteTextures(1, &s.texture);
    }

    if(s.gl)
    {
        SDL_GL_DeleteContext(s.gl);
    }

    if(s.window)
    {
        SDL_DestroyWindow(s.window);
    }

    if(s.sdl_initialized)
    {
        SDL_Quit();
    }
}

bool gui::ok() const
{
    return m_impl && m_impl->ready;
}

bool gui::closed() const
{
    return !m_impl || m_impl->closed;
}

void gui::upload_frame( const CImg<std::uint8_t>& image )
{
    impl& s = *m_impl;

    const int width = static_cast<int>(image.width());
    const int height = static_cast<int>(image.height());

    if(width <= 0 || height <= 0 || image.spectrum() < 3)
    {
        return;
    }

    if(s.texture == 0 || s.texture_w != width || s.texture_h != height)
    {
        if(s.texture != 0)
        {
            glDeleteTextures(1, &s.texture);
            s.texture = 0;
        }

        glGenTextures(1, &s.texture);
        glBindTexture(GL_TEXTURE_2D, s.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, width, height, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        s.texture_w = width;
        s.texture_h = height;
    }

    // CImg stores pixels planar; OpenGL wants interleaved RGB
    CImg<std::uint8_t> rgb = image;
    rgb.permute_axes("cxyz");

    glBindTexture(GL_TEXTURE_2D, s.texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
}

void gui::draw_preview()
{
    impl& s = *m_impl;

    if(s.texture == 0)
    {
        ImGui::TextDisabled("waiting for a camera frame...");
        return;
    }

    const ImVec2 region = ImGui::GetContentRegionAvail();
    const float image_w = static_cast<float>(s.texture_w);
    const float image_h = static_cast<float>(s.texture_h);

    const float scale = std::max(std::min(region.x / image_w, region.y / image_h), 0.05f);
    const ImVec2 size(image_w * scale, image_h * scale);

    const ImVec2 cursor = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(cursor.x + (region.x - size.x) * 0.5f,
                               cursor.y + (region.y - size.y) * 0.5f));
    ImGui::Image(static_cast<ImTextureID>(s.texture), size);

    if(!s.show_boxes)
    {
        return;
    }

    // Overlay the boxes of the latest completed detection. They come from a frame
    // the worker saw slightly earlier than the live preview, so they trail the
    // image by about one inference, which is fine for a nearly static camera.
    const std::vector<overlay_box> boxes = s.state.overlay();
    if(boxes.empty())
    {
        return;
    }

    const ImVec2 rect_min = ImGui::GetItemRectMin();
    const ImVec2 rect_max = ImGui::GetItemRectMax();
    const ImVec2 rect_size(rect_max.x - rect_min.x, rect_max.y - rect_min.y);

    ImDrawList* draw_list = ImGui::GetWindowDrawList();

    for(const overlay_box& box : boxes)
    {
        const float x0 = rect_min.x + (box.x - box.w * 0.5f) * rect_size.x;
        const float y0 = rect_min.y + (box.y - box.h * 0.5f) * rect_size.y;
        const float x1 = rect_min.x + (box.x + box.w * 0.5f) * rect_size.x;
        const float y1 = rect_min.y + (box.y + box.h * 0.5f) * rect_size.y;

        const ImVec2 top_left(std::clamp(x0, rect_min.x, rect_max.x), std::clamp(y0, rect_min.y, rect_max.y));
        const ImVec2 bottom_right(std::clamp(x1, rect_min.x, rect_max.x), std::clamp(y1, rect_min.y, rect_max.y));

        const ImU32 color = box.bird ? IM_COL32(70, 230, 110, 255) : IM_COL32(255, 180, 70, 255);
        draw_list->AddRect(top_left, bottom_right, color, 0.0f, 2.0f);

        char label[64];
        std::snprintf(label, sizeof(label), "%s %.2f", box.name.c_str(), static_cast<double>(box.prob));

        const ImVec2 text_size = ImGui::CalcTextSize(label);
        ImVec2 text_pos(top_left.x + 3.0f, top_left.y + 2.0f);

        // keep the tag inside the image
        if(text_pos.x + text_size.x > rect_max.x)
        {
            text_pos.x = std::max(rect_min.x, rect_max.x - text_size.x - 2.0f);
        }
        if(text_pos.y + text_size.y > rect_max.y)
        {
            text_pos.y = std::max(rect_min.y, rect_max.y - text_size.y - 2.0f);
        }

        draw_list->AddRectFilled(ImVec2(text_pos.x - 2.0f, text_pos.y - 1.0f),
                                 ImVec2(text_pos.x + text_size.x + 2.0f, text_pos.y + text_size.y + 1.0f),
                                 IM_COL32(0, 0, 0, 150));
        draw_list->AddText(text_pos, color, label);
    }
}

void gui::draw_controls()
{
    impl& s = *m_impl;

    ImGui::Text("Capture %.1f fps", static_cast<double>(s.capture_fps));
    ImGui::SameLine();
    ImGui::Text("| Detection %.1f /s", static_cast<double>(s.detection_fps));

    ImGui::Spacing();

    ImGui::PushItemWidth(230.0f);

    bool paused = s.state.paused.load();
    if(ImGui::Checkbox("Pause detection", &paused))
    {
        s.state.paused.store(paused);
    }

    ImGui::Checkbox("Show bounding boxes", &s.show_boxes);

    float bird_threshold = s.state.bird_threshold.load();
    if(ImGui::SliderFloat("Bird threshold", &bird_threshold, 0.01f, 0.90f, "%.2f"))
    {
        s.state.bird_threshold.store(bird_threshold);
    }

    float log_threshold = s.state.log_threshold.load();
    if(ImGui::SliderFloat("Other classes threshold", &log_threshold, 0.05f, 0.95f, "%.2f"))
    {
        s.state.log_threshold.store(log_threshold);
    }

    ImGui::PopItemWidth();

    if(ImGui::Button("Save snapshot"))
    {
        s.state.snapshot_requests.fetch_add(1);
    }

    ImGui::SameLine();

    if(ImGui::Button("Quit"))
    {
        s.closed = true;
    }

    ImGui::SeparatorText("Status");
    ImGui::Text("Frames %d   Detections %d   Birds %d",
                s.state.frames_submitted.load(),
                s.state.detections.load(),
                s.state.birds.load());
    ImGui::Text("Inference %.0f ms", static_cast<double>(s.state.last_inference_ms.load()));

    if(s.state.paused.load())
    {
        ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.25f, 1.0f), "Detection paused");
    }

    ImGui::SeparatorText("Recent detections");

    const std::deque<detection_event> recent = s.state.recent_detections();

    if(recent.empty())
    {
        ImGui::TextDisabled("none yet");
    }
    else
    {
        const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                     ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings;

        if(ImGui::BeginTable("recent", 3, flags))
        {
            ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 88.0f);
            ImGui::TableSetupColumn("Objects", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 52.0f);
            ImGui::TableHeadersRow();

            for(auto it = recent.rbegin(); it != recent.rend(); ++it)
            {
                ImGui::TableNextRow();

                ImGui::TableSetColumnIndex(0);
                const std::string time = it->time.size() >= 19 ? it->time.substr(11, 8) : it->time;
                ImGui::TextUnformatted(time.c_str());

                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(it->objects.c_str());

                ImGui::TableSetColumnIndex(2);
                if(it->bird)
                {
                    ImGui::TextColored(ImVec4(0.40f, 0.95f, 0.45f, 1.0f), "BIRD");
                }
                else
                {
                    ImGui::TextDisabled("no");
                }
            }

            ImGui::EndTable();
        }
    }

    ImGui::SeparatorText("Log");

    if(ImGui::BeginChild("##log", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
    {
        const std::deque<std::string> lines = s.state.log_lines();

        // keep following the tail unless the user scrolled up
        const bool follow = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;

        for(const std::string& line : lines)
        {
            ImGui::TextUnformatted(line.c_str());
        }

        if(follow)
        {
            ImGui::SetScrollHereY(1.0f);
        }
    }
    ImGui::EndChild();
}

void gui::draw_ui()
{
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 10.0f));
    ImGui::Begin("birdeos", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoBringToFrontOnFocus |
                 ImGuiWindowFlags_NoSavedSettings);

    const float panel_width = 470.0f;
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const float preview_width = std::max(available.x - panel_width - ImGui::GetStyle().ItemSpacing.x, 240.0f);

    ImGui::BeginChild("##preview", ImVec2(preview_width, 0.0f), ImGuiChildFlags_Borders);
    draw_preview();
    ImGui::EndChild();

    ImGui::SameLine();

    ImGui::BeginChild("##controls", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    draw_controls();
    ImGui::EndChild();

    ImGui::End();
    ImGui::PopStyleVar();
}

void gui::render( const CImg<std::uint8_t>& image )
{
    if(!m_impl || !m_impl->ready)
    {
        return;
    }

    impl& s = *m_impl;

    SDL_Event event;
    while(SDL_PollEvent(&event))
    {
        ImGui_ImplSDL2_ProcessEvent(&event);

        if(event.type == SDL_QUIT)
        {
            s.closed = true;
        }
        else if(event.type == SDL_WINDOWEVENT &&
                event.window.event == SDL_WINDOWEVENT_CLOSE &&
                event.window.windowID == SDL_GetWindowID(s.window))
        {
            s.closed = true;
        }
    }

    if(s.closed)
    {
        return;
    }

    ++s.capture_frames;
    const float capture_elapsed = seconds_since(s.capture_since);
    if(capture_elapsed >= 0.5f)
    {
        s.capture_fps = static_cast<float>(s.capture_frames) / capture_elapsed;
        s.capture_frames = 0;
        s.capture_since = std::chrono::steady_clock::now();
    }

    const auto now = std::chrono::steady_clock::now();
    const int detections = s.state.detections.load();

    s.detection_samples.emplace_back(now, detections);
    while(s.detection_samples.size() > 1 &&
          std::chrono::duration<float>(now - s.detection_samples.front().first).count() > 5.0f)
    {
        s.detection_samples.pop_front();
    }

    if(s.detection_samples.size() > 1)
    {
        const auto& oldest = s.detection_samples.front();
        const float window = std::chrono::duration<float>(now - oldest.first).count();

        if(window >= 0.5f)
        {
            s.detection_fps = static_cast<float>(detections - oldest.second) / window;
        }
    }

    upload_frame(image);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();

    draw_ui();

    ImGui::Render();

    int width = 0;
    int height = 0;
    SDL_GL_GetDrawableSize(s.window, &width, &height);
    glViewport(0, 0, width, height);
    glClearColor(0.06f, 0.07f, 0.08f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    SDL_GL_SwapWindow(s.window);
}
