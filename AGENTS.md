# birdeos AGENTS.md

Automatic bird detection from a Canon EOS camera live view (EDSDK) using YOLOv3-tiny (darknet, CPU) or YOLOv5s on a Coral Edge TPU. No tests, lint, or CI — a successful build is the only verification.

## Build

- `mkdir -p build && cd build && cmake .. && make` — produces `build/birdeos`
- C++20 required; `-Wall -Wconversion` are enabled, so conversion warnings are errors in practice
- `-D__MACOS__` is defined in CMakeLists.txt; do not remove
- Requires SDL2 (`/usr/local/include/SDL2` + `libSDL2`, or `libsdl2-dev` on Linux) and OpenGL; XQuartz/X11 is no longer needed
- CImg is compiled with `cimg_display=0` (no X11); the window is SDL2 + OpenGL 3.2 core
- `build*` is gitignored; do not commit build artifacts
- Edge TPU support is macOS x86_64 only: run `scripts/setup_tpu.sh` once (Python 3.9 venv + pycoral + `models/yolov5s-int8_edgetpu_160.tflite`); `.tpu-venv/` and `models/` are gitignored

## Sources

- CMake `sources_list` is an explicit list (`app/src/main.cpp`, `lib/src/detection_worker.cpp`, `lib/src/tpu_detector.cpp`, `lib/src/gui.cpp`, `lib/src/eospp.cpp`) — new `.cpp` files must be added to `CMakeLists.txt`
- `lib/src/app_state.h` is the UI/worker contract: atomics for pause + thresholds + counters, mutex-protected ring buffers for recent detections and log lines
- `lib/src/detection.h` is the backend contract (`detection_backend`, `detection_result`, `object_detection`); `darknetpp` and `tpu_detector` both implement it, so `detection_worker` and the GUI stay backend-agnostic
- `darknetpp` is header-only (`lib/src/darknetpp.h`), no `.cpp`; `tpu_detector` has a `.cpp` and a Python sidecar in `lib/tpu/`
- `lib/src/log.h` is header-only: `birdeos::log(msg, error)` prints one timestamped line (`[YYYY-MM-DD HH:MM:SS.mmm]`) under a mutex, so capture- and worker-thread messages never interleave

## Third-party bundles (do not move)

- `3rd_parties/EDSDK/` — EDSDK framework, linked via CMake `find_library` search path
- `3rd_parties/darknet/` — `libdarknet.so` + `darknet.h` built from the `../darknet` clone (CPU, OpenCV off); must be on `DYLD_LIBRARY_PATH` at runtime. To refresh: build `../darknet` with `-DENABLE_OPENCV=OFF -DENABLE_CUDA=OFF`, copy the built `libdarknet.dylib` here as `libdarknet.so` (set its install name to the bare `libdarknet.so` via `install_name_tool -id` so `DYLD_LIBRARY_PATH` resolves it), and sync `darknet.h` from `../darknet/include/darknet.h`
- `3rd_parties/CImg/` — header-only
- `3rd_parties/imgui/` — Dear ImGui v1.93.1 (SDL2 + OpenGL3 backends), built as the separate `imgui` CMake target so project warning flags do not apply to it; only the files actually used are vendored
- jpeg comes from Homebrew (`/usr/local/opt/jpeg`, keg-only) — paths wired in `CMakeLists.txt`

## Runtime

- Run from the repo root. The CPU backend loads its model once (ctor) via relative paths `cfg/coco.data`, `cfg/yolov3-tiny.cfg`, `data/yolov3-tiny.weights`; missing files throw at startup
- Backend selection: `birdeos` uses the Edge TPU automatically when `.tpu-venv/bin/python` and `models/yolov5s-int8_edgetpu_160.tflite` exist; `--cpu` forces darknet, `--tpu` requires the TPU setup, and `--tpu-python PATH` / `--tpu-model PATH` override the defaults
- `./start.sh` sets `DYLD_LIBRARY_PATH` then runs `./build/birdeos`; if running the binary directly, prepend `DYLD_LIBRARY_PATH=$PWD/3rd_parties/darknet` (the executable links `libdarknet` even in TPU mode)
- A connected EOS camera is required for live view: no camera → clean failure with exit code 2 (`no camera detected`)
- Live view needs `kEdsPropID_Evf_Mode = 1` set before the output device — some models otherwise reject every download with `DEVICE_BUSY` (129)
- `EDS_ERR_OBJECT_NOTREADY` (0xA102) / `DEVICE_BUSY` while live view spins up are transient, but the camera needs idle time between attempts: retry with a delay, a tight retry loop never succeeds (see `start_live`)
- EDSDK delivers events on the **main thread's run loop** (`CMacPtpHelper::PollingEvent`), which SDL pumps inside `window.render()`. Never hold `eospp::m_mutex` (or any lock a handler takes) across the live view loop: the output-device `condition_variable` wait must be scoped to its own block, otherwise `handle_property_event` deadlocks against the main thread and the app freezes right after the first frame (check with `sample <pid> 1`) — the wait also has a 5 s timeout so a missing notification cannot hang startup
- The GUI is a native SDL2 window (no XQuartz/X11); the app exits when the window is closed or the **Quit** button is pressed
- The live view loop runs until the GUI window is closed, then tears down the session (close + SDK terminate in `~eospp`); failures exit nonzero
- `start.sh` is executable and is the intended launcher

## Detection backends

- Both backends return the same `detection_result` (`bird` + `objects`): bird hits at any confidence above the bird threshold, other classes only above the log threshold (`birdeos::default_bird_thresh` = `0.05f`, `birdeos::default_log_thresh` = `0.25f` in `lib/src/app_state.h`, both settable from the GUI)
- Single-image test CLI: `./build/birdeos [--cpu|--tpu] <image.jpg>` — no camera needed; prints one `objects: ... -> BIRD!!!`/`NOT A BIRD!!!` line, exit 0 = bird, 1 = no bird, 2 = error (usage, unreadable file, backend failure)
- Detection runs on a worker thread (`lib/src/detection_worker.*`): the capture loop only publishes the newest frame and drops intermediate ones, so preview keeps camera rate (~17 fps). Keep EDSDK, SDL and OpenGL calls on the capture/UI thread and backend calls on the worker — they are not thread-safe across threads
- `detection_worker` starts its thread in the constructor body, after the mutex/condition variable/mailbox members are initialized; starting it in the initializer list races with member construction (`mutex lock failed: Invalid argument`)

### CPU backend (darknetpp)

- `detect(const uint8_t*, int, int)` (live view buffer) or `detect(const string&)` (JPEG file)
- Uses the public darknet API: `load_network_custom` once in the ctor, then `network_predict_image` (letters to net size internally) + `get_network_boxes` + `free_detections` per call — do NOT call per-frame network loading (the old `test_detector_image` path reloaded the 35 MB weights every frame)
- A detection counts as a bird when COCO class 14 is the argmax class and prob ≥ the bird threshold, hier 0.5; other classes use `data/coco.names` via `get_metadata`
- No NMS is applied after `get_network_boxes`, so low-threshold bird detections can appear as duplicate overlapping boxes

### Edge TPU backend (tpu_detector)

- macOS has no linkable TensorFlow Lite / libedgetpu C API (Coral ships Python wheels only), so `lib/src/tpu_detector.*` forks `lib/tpu/tpu_detector.py` as a sidecar and talks over stdin/stdout; the model stays loaded and one inference runs per frame
- Protocol: app → sidecar `"<w> <h> <bird_threshold> <log_threshold>\n"` + planar RGB bytes; sidecar → app `"<count>\n"` + `"<name>\t<prob>\t<x>\t<y>\t<w>\t<h>\n"` lines. Boxes are normalized to the original frame (center + size); the app re-applies the bird/other-class thresholds
- The sidecar uses the precompiled `yolov5s-int8_edgetpu_160.tflite` (uint8 `[1,160,160,3]` in, uint8 `[1,1575,85]` out): letterbox to 160×160, dequantize, per-class NMS at IoU 0.45, then map normalized canvas coords back to the frame. Steady inference is ~19 ms; first load is ~3 s, which happens once at startup
- `scripts/setup_tpu.sh` creates `.tpu-venv` with Python 3.9 (`/usr/bin/python3`), installs `pycoral~=2.0` + `tflite-runtime` + `numpy<2` + Pillow, patches the throttled `libedgetpu.1.0.dylib` (Homebrew libusb path, ad-hoc codesign) into `pycoral/pybind/`, and downloads the model (checksum checked)
- The sidecar inherits stderr, so Python tracebacks show on the terminal; a dead sidecar makes `detect()` throw and the worker sets `failed()` (the app reports it on exit)
- Closing stdin makes the sidecar exit; `~tpu_detector` closes the pipe then `waitpid`s, so no orphan Python process is left behind

## GUI (Dear ImGui)

- `lib/src/gui.*` — SDL2 window + OpenGL 3.2 core + Dear ImGui, all on the main thread. The loop calls `window.render(image)` once per captured frame, so the UI refresh rate equals the camera rate (~17 fps)
- The JPEG frame is uploaded as a GL texture (`CImg` is planar, `permute_axes("cxyz")` makes it interleaved) and drawn with `ImGui::Image`, scaled to fit
- Panels: live preview, pause-detection checkbox, bird/other-class threshold sliders, snapshot button, capture/detection rates, frame/detection/bird counters, inference time, recent-detections table, and a log pane mirroring `birdeos::log`
- Bounding boxes: the worker publishes the latest detection's boxes to `app_state` (`set_overlay`/`overlay`, `overlay_box`); `draw_preview` maps normalized center/size coords (`detection.bbox`, stretched to net size with `relative=1, letter=0`) onto the scaled image rect via `ImDrawList` (green = bird, amber = other classes), toggleable with "Show bounding boxes". They trail the preview by roughly one inference
- Controls are applied through `app_state`: the worker reads thresholds/pause/snapshot requests each iteration, so the UI never touches the network or the camera
- `birdeos::set_log_sink` (in `lib/src/log.h`) mirrors every log line into the UI; the ring buffers cap memory (`max_recent` = 50, `max_log_lines` = 300)
- `main` is a function-try-block: its `catch` runs **after** the locals are destroyed, and EDSDK threads can log during shutdown. The sink therefore holds a `weak_ptr<app_state>` (never a raw reference) — a dangling sink aborts the process with `mutex lock failed: Invalid argument`

## Entry point

- `app/src/main.cpp` — sequence: parse `--cpu`/`--tpu` options → create the selected backend (darknet ctor or TPU sidecar, both throw if their model/venv is missing) → `birds/` → `app_state` + log sink → detection worker → callback → `eos.init()` → `detect_camera()` → `gui` window → `register_image_callback()` → `start_live(window)` → `worker.stop()` → `stop_live()`
- Callback only publishes the frame to the detection worker; detection, the beep and `birds/birdN.jpg` saving run on the worker thread (counter is a worker member, resets per run)
- Detection logs look like `[timestamp] objects: bird 0.46, person 0.62 -> BIRD!!! saved birds/bird1.jpg`; `nothing` means no box passed the thresholds
