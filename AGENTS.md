# birdeos AGENTS.md

Automatic bird detection from a Canon EOS camera live view (EDSDK) using YOLOv3-tiny (darknet). No tests, lint, or CI — a successful build is the only verification.

## Build

- `mkdir -p build && cd build && cmake .. && make` — produces `build/birdeos`
- C++20 required; `-Wall -Wconversion` are enabled, so conversion warnings are errors in practice
- `-D__MACOS__` is defined in CMakeLists.txt; do not remove
- Requires XQuartz: X11 headers/libs come from `/opt/X11` — configure fails without it
- `build*` is gitignored; do not commit build artifacts

## Sources

- CMake `sources_list` is an explicit list (`app/src/main.cpp`, `lib/src/detection_worker.cpp`, `lib/src/gui.cpp`, `lib/src/eospp.cpp`) — new `.cpp` files must be added to `CMakeLists.txt`
- `darknetpp` is header-only (`lib/src/darknetpp.h`), no `.cpp`
- `lib/src/log.h` is header-only: `birdeos::log(msg, error)` prints one timestamped line (`[YYYY-MM-DD HH:MM:SS.mmm]`) under a mutex, so capture- and worker-thread messages never interleave

## Third-party bundles (do not move)

- `3rd_parties/EDSDK/` — EDSDK framework, linked via CMake `find_library` search path
- `3rd_parties/darknet/` — `libdarknet.so` + `darknet.h` built from the `../darknet` clone (CPU, OpenCV off); must be on `DYLD_LIBRARY_PATH` at runtime. To refresh: build `../darknet` with `-DENABLE_OPENCV=OFF -DENABLE_CUDA=OFF`, copy the built `libdarknet.dylib` here as `libdarknet.so` (set its install name to the bare `libdarknet.so` via `install_name_tool -id` so `DYLD_LIBRARY_PATH` resolves it), and sync `darknet.h` from `../darknet/include/darknet.h`
- `3rd_parties/CImg/` — header-only
- jpeg comes from Homebrew (`/usr/local/opt/jpeg`, keg-only) — paths wired in `CMakeLists.txt`

## Runtime

- Run from the repo root: `darknetpp` loads the model once (ctor) via relative paths `cfg/coco.data`, `cfg/yolov3-tiny.cfg`, `data/yolov3-tiny.weights`; missing files throw at startup
- `./start.sh` sets `DYLD_LIBRARY_PATH` then runs `./build/birdeos`; if running the binary directly, prepend `DYLD_LIBRARY_PATH=$PWD/3rd_parties/darknet`
- A connected EOS camera is required for live view: no camera → clean failure with exit code 2 (`no camera detected`)
- Live view needs `kEdsPropID_Evf_Mode = 1` set before the output device — some models otherwise reject every download with `DEVICE_BUSY` (129)
- `EDS_ERR_OBJECT_NOTREADY` (0xA102) / `DEVICE_BUSY` while live view spins up are transient, but the camera needs idle time between attempts: retry with a delay, a tight retry loop never succeeds (see `start_live`)
- The GUI needs XQuartz running (`open -a XQuartz`); the app exits when the window is closed
- The live view loop runs until the GUI window is closed, then tears down the session (close + SDK terminate in `~eospp`); failures exit nonzero

## Bird detection (darknetpp)

- `detect(const uint8_t*, int, int)` (live view buffer) or `detect(const string&)` (JPEG file) — return a `detection_result` where `bird` says whether a bird was found
- Single-image test CLI: `./build/birdeos <image.jpg>` — no camera needed; prints one `objects: ... -> BIRD!!!`/`NOT A BIRD!!!` line, exit 0 = bird, 1 = no bird, 2 = error (usage, unreadable file)
- Detection uses the public darknet API: `load_network_custom` once in the ctor, then `network_predict_image` (letters to net size internally) + `get_network_boxes` + `free_detections` per call — do NOT call per-frame network loading (the old `test_detector_image` path reloaded the 35 MB weights every frame)
- A detection counts as a bird when COCO class 14 is the argmax class and prob ≥ threshold `BIRD_THRESH` = `0.05f` (`lib/src/darknetpp.h:14`), hier 0.5
- `detect()` returns a `detection_result` (`bird` + `objects` with COCO names from `data/coco.names` via `get_metadata`): bird hits are listed at any confidence, other classes only above `LOG_THRESH` = `0.25f` so the low bird threshold does not flood the log
- Detection runs on a worker thread (`lib/src/detection_worker.*`): the capture loop only publishes the newest frame and drops intermediate ones, so preview keeps camera rate (~17 fps) while inference runs at ~1–2 fps. Keep EDSDK/X11 calls on the capture thread and darknet calls on the worker — they are not thread-safe across threads
- CImg stores pixels planar, not interleaved — code uses `permute_axes("cxyz")` before `copy_image_from_bytes` (which expects interleaved RGB); keep that conversion

## Entry point

- `app/src/main.cpp` — sequence: create `birds/` → `darknetpp` ctor (loads network, throws if model files missing) → detection worker → callback → `eos.init()` → `detect_camera()` → `register_image_callback()` → `start_live()` → `worker.stop()` → `stop_live()`
- Callback only publishes the frame to the detection worker; detection, the beep and `birds/birdN.jpg` saving run on the worker thread (counter is a worker member, resets per run)
- Detection logs look like `[timestamp] objects: bird 0.46, person 0.62 -> BIRD!!! saved birds/bird1.jpg`; `nothing` means no box passed the thresholds
