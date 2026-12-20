cmake_minimum_required (VERSION 3.24)
project (birdeos)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

add_definitions(-D__MACOS__)

find_path(SDL2_INCLUDE_DIR NAMES SDL.h PATH_SUFFIXES SDL2)
find_library(SDL2_LIBRARY NAMES SDL2)
find_package(OpenGL REQUIRED)

if(NOT SDL2_INCLUDE_DIR OR NOT SDL2_LIBRARY)
    message(FATAL_ERROR "SDL2 not found: install it (brew install sdl2 / apt install libsdl2-dev)")
endif()

# vendored Dear ImGui; built as its own target so the project warning flags stay off it
set(imgui_sources
    3rd_parties/imgui/imgui.cpp
    3rd_parties/imgui/imgui_draw.cpp
    3rd_parties/imgui/imgui_tables.cpp
    3rd_parties/imgui/imgui_widgets.cpp
    3rd_parties/imgui/backends/imgui_impl_sdl2.cpp
    3rd_parties/imgui/backends/imgui_impl_opengl3.cpp
)

add_library(imgui STATIC ${imgui_sources})
target_include_directories(imgui SYSTEM PUBLIC
    "3rd_parties/imgui"
    "3rd_parties/imgui/backends"
    ${SDL2_INCLUDE_DIR}
)
target_compile_definitions(imgui PUBLIC GL_SILENCE_DEPRECATION)
target_link_libraries(imgui PUBLIC ${SDL2_LIBRARY} OpenGL::GL ${CMAKE_DL_LIBS})

set (sources_list
    app/src/main.cpp

    lib/src/detection_worker.cpp
    lib/src/tpu_detector.cpp
    lib/src/gui.cpp
    lib/src/eospp.cpp
)

set (headers_list
    lib/src/app_state.h
    lib/src/detection.h
    lib/src/detection_worker.h
    lib/src/tpu_detector.h
    lib/src/log.h
    lib/src/gui.h
    lib/src/eospp.h
)

add_executable(birdeos ${sources_list} ${headers_list})

target_compile_options(birdeos PRIVATE "-Wall" "-Wconversion")

# CImg defaults to X11 on Unix; we render with SDL/OpenGL instead
target_compile_definitions(birdeos PRIVATE cimg_display=0)

target_include_directories(birdeos SYSTEM PRIVATE
    "3rd_parties/EDSDK/Header"
    "3rd_parties/CImg"
    "3rd_parties/darknet"

    "/usr/local/opt/jpeg/include"
    "/usr/local/include"
)

target_include_directories(birdeos PRIVATE
    "lib/src"
)

target_link_directories(birdeos PRIVATE
    "3rd_parties/darknet"

    "/usr/local/opt/jpeg/lib"
    "/usr/local/lib"
)

find_library(EDSDK_LIBRARY EDSDK "${CMAKE_CURRENT_SOURCE_DIR}/3rd_parties/EDSDK/Framework")

target_link_libraries(birdeos PRIVATE
    imgui
    ${EDSDK_LIBRARY}
    darknet
    jpeg
)
