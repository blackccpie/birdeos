#!/usr/bin/env python3
"""Edge TPU YOLO sidecar for birdeos.

The C++ app talks to this process over stdin/stdout:

  app -> sidecar:  "<w> <h> <bird_threshold> <log_threshold>\\n" + planar RGB bytes
  sidecar -> app:  "<count>\\n" + count lines of "<name>\\t<prob>\\t<x>\\t<y>\\t<w>\\t<h>\\n"

It expects a YOLOv5-style EdgeTPU model (yolov5n-int8_edgetpu_160.tflite) with
a uint8 [1, 160, 160, 3] input and a uint8 [1, N, 85] output holding normalized
xywh + objectness + 80 COCO classes. Boxes are returned normalized to the
original frame (center x/y, width, height in [0, 1]). Diagnostics go to stderr.

Only numpy, Pillow and pycoral/tflite_runtime are required (no OpenCV).
"""

import sys

import numpy as np
from PIL import Image
from pycoral.utils import edgetpu

COCO_NAMES = [
    "person", "bicycle", "car", "motorcycle", "airplane", "bus", "train", "truck", "boat",
    "traffic light", "fire hydrant", "stop sign", "parking meter", "bench", "bird", "cat",
    "dog", "horse", "sheep", "cow", "elephant", "bear", "zebra", "giraffe", "backpack",
    "umbrella", "handbag", "tie", "suitcase", "frisbee", "skis", "snowboard", "sports ball",
    "kite", "baseball bat", "baseball glove", "skateboard", "surfboard", "tennis racket",
    "bottle", "wine glass", "cup", "fork", "knife", "spoon", "bowl", "banana", "apple",
    "sandwich", "orange", "broccoli", "carrot", "hot dog", "pizza", "donut", "cake", "chair",
    "couch", "potted plant", "bed", "dining table", "toilet", "tv", "laptop", "mouse",
    "remote", "keyboard", "cell phone", "microwave", "oven", "toaster", "sink", "refrigerator",
    "book", "clock", "vase", "scissors", "teddy bear", "hair drier", "toothbrush",
]

NMS_IOU = 0.45
LETTERBOX_GRAY = 114


def nms(boxes, scores, iou_threshold):
    """Greedy NMS on xyxy boxes, returns kept indices ordered by score."""
    order = scores.argsort()[::-1]
    keep = []

    x1 = boxes[:, 0]
    y1 = boxes[:, 1]
    x2 = boxes[:, 2]
    y2 = boxes[:, 3]
    areas = (x2 - x1) * (y2 - y1)

    while order.size > 0:
        i = int(order[0])
        keep.append(i)

        rest = order[1:]
        xx1 = np.maximum(x1[i], x1[rest])
        yy1 = np.maximum(y1[i], y1[rest])
        xx2 = np.minimum(x2[i], x2[rest])
        yy2 = np.minimum(y2[i], y2[rest])

        inter = np.maximum(0.0, xx2 - xx1) * np.maximum(0.0, yy2 - yy1)
        iou = inter / (areas[i] + areas[rest] - inter + 1e-9)
        order = rest[iou <= iou_threshold]

    return keep


class YoloEdgeTpu:
    def __init__(self, model_path):
        self.interpreter = edgetpu.make_interpreter(model_path)
        self.interpreter.allocate_tensors()

        inp = self.interpreter.get_input_details()[0]
        out = self.interpreter.get_output_details()[0]

        self.input_index = inp["index"]
        self.output_index = out["index"]
        self.input_size = int(inp["shape"][1])
        self.input_scale, self.input_zero = inp["quantization"]
        self.output_scale, self.output_zero = out["quantization"]

        if self.input_scale < 1e-9:
            self.input_scale = 1.0
        if self.output_scale < 1e-9:
            self.output_scale = 1.0

        if int(inp["shape"][3]) != 3:
            raise RuntimeError("expected an HWC 3-channel input, got %r" % (inp["shape"],))

    def detect(self, rgb, w, h, conf_threshold):
        """rgb: planar RGB uint8 (3, h, w). Returns list of dicts in frame-normalized coords."""
        isz = self.input_size

        # CImg stores planar (3, h, w); the model wants HWC
        frame = np.frombuffer(rgb, dtype=np.uint8, count=3 * w * h).reshape(3, h, w)
        frame = np.ascontiguousarray(frame.transpose(1, 2, 0))

        # letterbox: keep aspect, scale to fit, pad bottom/right with gray
        scale = isz / max(w, h)
        nw = max(1, int(round(w * scale)))
        nh = max(1, int(round(h * scale)))
        resized = Image.fromarray(frame).resize((nw, nh), Image.BILINEAR)

        canvas = np.full((isz, isz, 3), LETTERBOX_GRAY, dtype=np.uint8)
        canvas[:nh, :nw] = np.asarray(resized)

        quantized = (canvas.astype(np.float32) / self.input_scale + self.input_zero).astype(np.uint8)
        self.interpreter.set_tensor(self.input_index, quantized[np.newaxis])
        self.interpreter.invoke()

        raw = self.interpreter.get_tensor(self.output_index)
        pred = (raw.astype(np.float32) - self.output_zero) * self.output_scale
        pred = pred[0]  # (N, 85)

        obj_conf = pred[:, 4]
        cls_scores = pred[:, 5:]
        cls_ids = cls_scores.argmax(axis=1)
        scores = obj_conf * cls_scores[np.arange(pred.shape[0]), cls_ids]

        mask = scores > conf_threshold
        if not np.any(mask):
            return []

        xywh = pred[mask, :4]
        scores = scores[mask]
        cls_ids = cls_ids[mask]

        # normalized canvas xywh (center) -> xyxy for NMS
        xyxy = np.stack(
            [
                xywh[:, 0] - xywh[:, 2] / 2,
                xywh[:, 1] - xywh[:, 3] / 2,
                xywh[:, 0] + xywh[:, 2] / 2,
                xywh[:, 1] + xywh[:, 3] / 2,
            ],
            axis=1,
        )

        # per-class NMS (offset coordinates by class id, as in YOLOv5)
        offsets = cls_ids[:, None].astype(np.float32) * 4096.0
        keep = nms(xyxy + offsets, scores, NMS_IOU)

        # normalized canvas -> normalized original frame. The letterbox keeps one
        # scale and pads at the origin, so each axis maps by max(w, h) / dim.
        sx = max(w, h) / float(w)
        sy = max(w, h) / float(h)

        results = []
        for k in keep:
            c = int(cls_ids[k])
            if c >= len(COCO_NAMES):
                continue
            cx = float(xywh[k, 0]) * sx
            cy = float(xywh[k, 1]) * sy
            bw = float(xywh[k, 2]) * sx
            bh = float(xywh[k, 3]) * sy
            results.append(
                {
                    "name": COCO_NAMES[c],
                    "prob": float(scores[k]),
                    "x": cx,
                    "y": cy,
                    "w": bw,
                    "h": bh,
                }
            )

        return results


def main():
    if len(sys.argv) != 2:
        sys.stderr.write("usage: tpu_detector.py <model_edgetpu.tflite>\n")
        return 2

    try:
        model = YoloEdgeTpu(sys.argv[1])
    except Exception as e:  # noqa: BLE001 - report startup failure clearly
        sys.stderr.write("TPU detector startup failed: %s\n" % (e,))
        return 1

    stdin = sys.stdin.buffer
    stdout = sys.stdout

    while True:
        header = stdin.readline()
        if not header:
            return 0

        parts = header.split()
        if len(parts) != 4:
            sys.stderr.write("TPU detector: bad header %r\n" % (header,))
            return 1

        try:
            w = int(parts[0])
            h = int(parts[1])
            bird_thresh = float(parts[2])
            log_thresh = float(parts[3])
        except ValueError:
            sys.stderr.write("TPU detector: bad header %r\n" % (header,))
            return 1

        payload_len = w * h * 3
        rgb = stdin.read(payload_len)
        if rgb is None or len(rgb) != payload_len:
            return 0  # app closed the pipe

        # return candidates for either threshold; the app applies the same
        # bird/other-class filtering as the darknet backend
        conf_threshold = min(bird_thresh, log_thresh)

        try:
            objects = model.detect(rgb, w, h, conf_threshold)
        except Exception as e:  # noqa: BLE001 - surface inference errors
            sys.stderr.write("TPU detector inference failed: %s\n" % (e,))
            return 1

        out = ["%d\n" % len(objects)]
        for o in objects:
            out.append(
                "%s\t%.4f\t%.5f\t%.5f\t%.5f\t%.5f\n"
                % (o["name"], o["prob"], o["x"], o["y"], o["w"], o["h"])
            )
        stdout.write("".join(out))
        stdout.flush()


if __name__ == "__main__":
    sys.exit(main())
