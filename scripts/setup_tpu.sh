#!/usr/bin/env bash
# Sets up the Coral Edge TPU inference environment used by the tpu-inference branch:
#   .tpu-venv/                                          Python 3.9 venv + pycoral/tflite-runtime
#   models/yolov5n-int8_edgetpu_160.tflite              TPU-compiled YOLOv5n (COCO, 160x160)
#
# macOS has no linkable libedgetpu C API (Coral only ships Python wheels), so the app
# runs lib/tpu/tpu_detector.py as a sidecar through .tpu-venv/bin/python.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VENV="${ROOT}/.tpu-venv"
MODEL="${ROOT}/models/yolov5n-int8_edgetpu_160.tflite"

MODEL_URL="https://github.com/jveitchmichaelis/edgetpu-yolo/raw/main/yolov5n-int8_edgetpu_160.tflite"
MODEL_SHA256="28135adc6954f9cb22c487c4c0b2c684bd686f9c8da27e224d18e6597a49957a"
RUNTIME_URL="https://github.com/google-coral/libedgetpu/releases/download/release-grouper/edgetpu_runtime_20221024.zip"

if [[ "$(uname -s)" != "Darwin" || "$(uname -m)" != "x86_64" ]]; then
    echo "ERROR: this script targets macOS x86_64 (the only platform with prebuilt pycoral 2.0 wheels)" >&2
    exit 1
fi

# Coral's macOS wheels only exist for Python 3.6-3.9; /usr/bin/python3 is 3.9 on macOS 12
PYTHON="${TPU_PYTHON:-/usr/bin/python3}"
if ! "$PYTHON" -c 'import sys; raise SystemExit(0 if sys.version_info[:2] == (3, 9) else 1)' 2>/dev/null; then
    echo "ERROR: need Python 3.9 for the Coral wheels ($PYTHON missing or wrong version; set TPU_PYTHON=...)" >&2
    exit 1
fi

# libedgetpu links against a MacPorts libusb path; Homebrew's libusb is repointed below
if ! command -v brew >/dev/null 2>&1; then
    echo "ERROR: Homebrew is required to install libusb" >&2
    exit 1
fi
if ! brew list --versions libusb >/dev/null 2>&1; then
    echo "==> installing Homebrew libusb"
    brew install libusb
fi
LIBUSB="$(brew --prefix libusb)/lib/libusb-1.0.0.dylib"

echo "==> creating $VENV"
if [[ ! -x "$VENV/bin/python" ]]; then
    "$PYTHON" -m venv "$VENV"
fi
"$VENV/bin/python" -m pip install --quiet --upgrade pip
"$VENV/bin/python" -m pip install --quiet \
    --extra-index-url https://google-coral.github.io/py-repo/ \
    "pycoral~=2.0" "tflite-runtime" "numpy<2" "Pillow"

# pycoral's native extension finds libedgetpu through @loader_path (pycoral/pybind/)
SITE="$("$VENV/bin/python" -c 'import sysconfig; print(sysconfig.get_path("purelib"))')"
PYBIND="${SITE}/pycoral/pybind"
if [[ ! -d "$PYBIND" ]]; then
    echo "ERROR: pycoral pybind directory not found: $PYBIND" >&2
    exit 1
fi

echo "==> installing throttled libedgetpu into $PYBIND"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
curl -fsSL -o "$TMP/runtime.zip" "$RUNTIME_URL"
mkdir -p "$TMP/out"
unzip -q "$TMP/runtime.zip" \
    "edgetpu_runtime/libedgetpu/throttled/darwin_x86_64/libedgetpu.1.0.dylib" \
    -d "$TMP/out"
DYLIB="$TMP/out/edgetpu_runtime/libedgetpu/throttled/darwin_x86_64/libedgetpu.1.0.dylib"
install_name_tool -id "@rpath/libedgetpu.1.dylib" "$DYLIB"
install_name_tool -change "/opt/local/lib/libusb-1.0.0.dylib" "$LIBUSB" "$DYLIB"
codesign --force --sign - "$DYLIB" >/dev/null 2>&1
cp "$DYLIB" "${PYBIND}/libedgetpu.1.0.dylib"
cp "$DYLIB" "${PYBIND}/libedgetpu.1.dylib"

echo "==> downloading model to $MODEL"
mkdir -p "$(dirname "$MODEL")"
curl -fsSL -o "${MODEL}.tmp" "$MODEL_URL"
if ! echo "${MODEL_SHA256}  ${MODEL}.tmp" | shasum -a 256 -c - >/dev/null; then
    rm -f "${MODEL}.tmp"
    echo "ERROR: downloaded model checksum mismatch" >&2
    exit 1
fi
mv "${MODEL}.tmp" "$MODEL"

echo "==> verifying"
"$VENV/bin/python" - <<'PY'
from pycoral.utils import edgetpu
print("edge TPU runtime:", edgetpu.get_runtime_version())
print("edge TPUs:", edgetpu.list_edge_tpus())
PY

echo "Done. Build and run from the repo root:"
echo "  mkdir -p build && cd build && cmake .. && make && cd .."
echo "  ./start.sh"
