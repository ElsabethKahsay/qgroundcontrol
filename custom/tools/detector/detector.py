#!/usr/bin/env python3
"""Object detector for Skywin GCS.

Runs next to the GCS on the same computer (laptop or Jetson). Reads video,
runs YOLOX (Apache-2.0) through ONNX Runtime, tracks objects across frames
and sends the results to the GCS as JSON over UDP on localhost.

Sources:
  a file path or rtsp:// URL     read with OpenCV
  udp:PORT                       H.264 over RTP, the way QGC receives video.
                                 Needs gst-launch-1.0. With --relay PORT2 the
                                 packets are passed on unchanged to PORT2, so
                                 QGC can listen there while we decode.

One datagram per processed frame:
  {"v":1, "frame":N, "t":unix_ms, "w":W, "h":H, "fps":F, "proc_ms":P,
   "objects":[{"id":3, "cls":0, "label":"person", "conf":0.81,
               "x":0.12, "y":0.40, "bw":0.05, "bh":0.20}, ...]}
x, y, bw, bh are the box's top-left corner and size, as fractions of the frame.
"""

import argparse
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import time

import cv2
import numpy as np
import onnxruntime as ort

COCO = [
    "person", "bicycle", "car", "motorcycle", "airplane", "bus", "train", "truck", "boat",
    "traffic light", "fire hydrant", "stop sign", "parking meter", "bench", "bird", "cat",
    "dog", "horse", "sheep", "cow", "elephant", "bear", "zebra", "giraffe", "backpack",
    "umbrella", "handbag", "tie", "suitcase", "frisbee", "skis", "snowboard", "sports ball",
    "kite", "baseball bat", "baseball glove", "skateboard", "surfboard", "tennis racket",
    "bottle", "wine glass", "cup", "fork", "knife", "spoon", "bowl", "banana", "apple",
    "sandwich", "orange", "broccoli", "carrot", "hot dog", "pizza", "donut", "cake", "chair",
    "couch", "potted plant", "bed", "dining table", "toilet", "tv", "laptop", "mouse",
    "remote", "keyboard", "cell phone", "microwave", "oven", "toaster", "sink",
    "refrigerator", "book", "clock", "vase", "scissors", "teddy bear", "hair drier",
    "toothbrush",
]

# The classes worth showing from the air; the rest are indoor objects
DEFAULT_CLASSES = ["person", "bicycle", "car", "motorcycle", "bus", "truck", "boat",
                   "airplane", "train", "bird", "dog", "horse", "sheep", "cow"]


class Yolox:
    def __init__(self, path, providers=None, threads=0):
        avail = ort.get_available_providers()
        if providers is None:
            providers = [p for p in ("TensorrtExecutionProvider", "CUDAExecutionProvider")
                         if p in avail] + ["CPUExecutionProvider"]
        opts = ort.SessionOptions()
        # ONNX Runtime's own choice was 2.5x slower on a laptop with mixed fast and slow cores.
        # Leave two cores for the GCS.
        opts.intra_op_num_threads = threads or max(1, min(16, (os.cpu_count() or 4) - 2))
        self.session = ort.InferenceSession(path, opts, providers=providers)
        self.provider = self.session.get_providers()[0]
        inp = self.session.get_inputs()[0]
        self.input_name = inp.name
        self.size = (int(inp.shape[2]), int(inp.shape[3]))
        self._grids, self._strides = self._make_grids(self.size)

    @staticmethod
    def _make_grids(size):
        grids, strides = [], []
        for s in (8, 16, 32):
            h, w = size[0] // s, size[1] // s
            xv, yv = np.meshgrid(np.arange(w), np.arange(h))
            grids.append(np.stack((xv, yv), 2).reshape(-1, 2))
            strides.append(np.full((h * w, 1), s))
        return np.concatenate(grids).astype(np.float32), np.concatenate(strides).astype(np.float32)

    def detect(self, frame, conf=0.35, nms=0.45, keep=None):
        h, w = frame.shape[:2]
        r = min(self.size[0] / h, self.size[1] / w)
        resized = cv2.resize(frame, (int(w * r), int(h * r)), interpolation=cv2.INTER_LINEAR)
        padded = np.full((self.size[0], self.size[1], 3), 114, dtype=np.uint8)
        padded[:resized.shape[0], :resized.shape[1]] = resized
        blob = padded.transpose(2, 0, 1)[None].astype(np.float32)

        out = self.session.run(None, {self.input_name: blob})[0][0]
        out[:, :2] = (out[:, :2] + self._grids) * self._strides
        out[:, 2:4] = np.exp(out[:, 2:4]) * self._strides

        scores = out[:, 4:5] * out[:, 5:]
        cls = scores.argmax(1)
        best = scores[np.arange(len(cls)), cls]
        mask = best >= conf
        if keep is not None:
            mask &= np.isin(cls, keep)
        if not mask.any():
            return []
        boxes, best, cls = out[mask, :4] / r, best[mask], cls[mask]
        xywh = np.column_stack((boxes[:, 0] - boxes[:, 2] / 2, boxes[:, 1] - boxes[:, 3] / 2,
                                boxes[:, 2], boxes[:, 3]))
        # Per-class NMS: shift each class far apart so boxes of different classes never suppress each other
        shifted = xywh.copy()
        shifted[:, :2] += cls[:, None] * 4096.0
        idx = cv2.dnn.NMSBoxes(shifted.tolist(), best.tolist(), conf, nms)
        idx = np.array(idx).reshape(-1)
        dets = []
        for i in idx:
            x, y, bw, bh = (float(v) for v in xywh[i])
            x0, y0 = max(0.0, x), max(0.0, y)
            x1, y1 = min(float(w), x + bw), min(float(h), y + bh)
            if x1 > x0 and y1 > y0:
                dets.append((x0, y0, x1 - x0, y1 - y0, float(best[i]), int(cls[i])))
        return dets


def iou(a, b):
    ax1, ay1, bx1, by1 = a[0] + a[2], a[1] + a[3], b[0] + b[2], b[1] + b[3]
    iw = min(ax1, bx1) - max(a[0], b[0])
    ih = min(ay1, by1) - max(a[1], b[1])
    if iw <= 0 or ih <= 0:
        return 0.0
    inter = iw * ih
    return inter / (a[2] * a[3] + b[2] * b[3] - inter)


class Tracker:
    """Greedy IoU tracker. A track is reported after min_hits matches and kept
    through max_age missed frames, so an ID survives a missed detection or two."""

    def __init__(self, iou_min=0.3, max_age=15, min_hits=2):
        self.iou_min, self.max_age, self.min_hits = iou_min, max_age, min_hits
        self.tracks = []
        self.next_id = 1

    def update(self, dets):
        pairs = []
        for ti, t in enumerate(self.tracks):
            for di, d in enumerate(dets):
                if t["cls"] == d[5]:
                    v = iou(t["box"], d[:4])
                    if v >= self.iou_min:
                        pairs.append((v, ti, di))
        pairs.sort(reverse=True)
        used_t, used_d = set(), set()
        for _, ti, di in pairs:
            if ti in used_t or di in used_d:
                continue
            used_t.add(ti)
            used_d.add(di)
            t, d = self.tracks[ti], dets[di]
            t.update(box=d[:4], conf=d[4], hits=t["hits"] + 1, missed=0)
        for ti, t in enumerate(self.tracks):
            if ti not in used_t:
                t["missed"] += 1
        for di, d in enumerate(dets):
            if di not in used_d:
                self.tracks.append(dict(id=None, box=d[:4], conf=d[4], cls=d[5], hits=1, missed=0))
        self.tracks = [t for t in self.tracks if t["missed"] <= self.max_age]
        shown = []
        for t in self.tracks:
            if t["hits"] >= self.min_hits and t["id"] is None:
                t["id"] = self.next_id
                self.next_id += 1
            if t["id"] is not None and t["missed"] == 0:
                shown.append(t)
        return shown


class OpenCvSource:
    def __init__(self, src):
        self.cap = cv2.VideoCapture(src)
        if not self.cap.isOpened():
            raise RuntimeError("cannot open %s" % src)
        self.fps = self.cap.get(cv2.CAP_PROP_FPS) or 0.0
        self.is_file = os.path.exists(src)

    def read(self):
        ok, frame = self.cap.read()
        return frame if ok else None

    def close(self):
        self.cap.release()


class GstUdpSource:
    """H.264 over RTP on a UDP port, decoded by a gst-launch-1.0 child process
    that writes raw BGR frames to its stdout."""

    def __init__(self, port, relay=None, width=960, height=540):
        if not shutil.which("gst-launch-1.0"):
            raise RuntimeError("gst-launch-1.0 not found: install gstreamer1.0-tools")
        self.w, self.h, self.fps, self.is_file = width, height, 0.0, False
        caps = "application/x-rtp,media=video,clock-rate=90000,encoding-name=H264,payload=96"
        # Frames we can't keep up with are dropped after decoding, whole, so we always get the newest.
        # Dropping before the decoder would break the H.264 stream.
        decode = ["rtph264depay", "!", "avdec_h264", "!", "videoconvert", "!", "videoscale", "!",
                  "video/x-raw,format=BGR,width=%d,height=%d" % (width, height), "!",
                  "queue", "leaky=downstream", "max-size-buffers=1", "!",
                  "fdsink", "fd=1", "sync=false", "async=false"]
        # reuse=false: if QGC also listens on this port, Linux gives the video to only one of us,
        # silently. Refuse to share it instead.
        cmd = ["gst-launch-1.0", "-q", "udpsrc", "port=%d" % port, "reuse=false", "caps=" + caps, "!"]
        if relay:
            cmd += ["tee", "name=t", "t.", "!", "queue", "!",
                    # async=false on both sinks: joining a running stream, the relay gets a packet at once
                    # but the decoder waits for a keyframe, and a sink waiting to preroll would block the tee
                    "udpsink", "host=127.0.0.1", "port=%d" % relay, "sync=false", "async=false",
                    "t.", "!", "queue", "!"]
        cmd += decode
        self.port, self.relay = port, relay
        self.proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, bufsize=0)
        self.frame_bytes = width * height * 3

    def read(self):
        buf = bytearray()
        while len(buf) < self.frame_bytes:
            chunk = self.proc.stdout.read(self.frame_bytes - len(buf))
            if not chunk:
                if self.proc.wait() != 0:
                    print("detector: could not read video on port %d. If the GCS is listening on that port, "
                          "set its video port to %s instead." % (self.port, self.relay or "the --relay port"),
                          file=sys.stderr)
                return None
            buf += chunk
        return np.frombuffer(bytes(buf), np.uint8).reshape(self.h, self.w, 3)

    def close(self):
        self.proc.terminate()
        try:
            self.proc.wait(2)
        except subprocess.TimeoutExpired:
            self.proc.kill()


def open_source(args):
    if args.source.startswith("udp:"):
        return GstUdpSource(int(args.source[4:]), args.relay)
    return OpenCvSource(args.source)


def draw(frame, objects):
    for o in objects:
        x, y, w, h = (int(v) for v in o["box"])
        cv2.rectangle(frame, (x, y), (x + w, y + h), (0, 255, 0), 2)
        cv2.putText(frame, "%d %s %.2f" % (o["id"], COCO[o["cls"]], o["conf"]), (x, max(12, y - 4)),
                    cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 1, cv2.LINE_AA)
    return frame


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("source", help="video file, rtsp:// URL or udp:PORT")
    ap.add_argument("--model", default=os.path.join(here, "models", "yolox_s.onnx"))
    ap.add_argument("--send", default="127.0.0.1:5700", help="where the GCS listens (host:port)")
    ap.add_argument("--relay", type=int, help="with udp:PORT, pass the video on to this port for QGC")
    ap.add_argument("--conf", type=float, default=0.35)
    ap.add_argument("--classes", default=",".join(DEFAULT_CLASSES),
                    help="comma-separated class names to keep, or 'all'")
    ap.add_argument("--cpu", action="store_true", help="use the CPU even if a GPU is available")
    ap.add_argument("--threads", type=int, default=0, help="CPU threads for the model (0 = all but two cores, at most 16)")
    ap.add_argument("--realtime", action="store_true",
                    help="for a file: play it at its own frame rate, dropping frames we can't keep up with")
    ap.add_argument("--save", help="write an annotated video here, to check the boxes by eye")
    ap.add_argument("--max-frames", type=int, default=0)
    args = ap.parse_args()

    # Stopped with SIGTERM (systemd, kill): finish like Ctrl+C so the GStreamer child is closed too
    signal.signal(signal.SIGTERM, lambda *_: (_ for _ in ()).throw(KeyboardInterrupt()))

    keep = None if args.classes == "all" else [COCO.index(c.strip()) for c in args.classes.split(",")]
    model = Yolox(args.model, ["CPUExecutionProvider"] if args.cpu else None, args.threads)
    src = open_source(args)
    host, port = args.send.rsplit(":", 1)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    dest = (host, int(port))
    tracker = Tracker()
    writer = None
    print("detector: %s on %s, sending to %s" % (os.path.basename(args.model), model.provider, args.send),
          file=sys.stderr)

    n, t_start, fps = 0, time.monotonic(), 0.0
    frame_period = 1.0 / src.fps if (args.realtime and src.is_file and src.fps > 0) else 0.0
    try:
        while True:
            if frame_period:
                # Skip to the frame that should be showing now
                due = int((time.monotonic() - t_start) / frame_period)
                while n < due:
                    if src.read() is None:
                        raise StopIteration
                    n += 1
            frame = src.read()
            if frame is None:
                break
            t_frame = int(time.time() * 1000)  # when we got the frame; the GCS shows now minus this as the delay
            t0 = time.monotonic()
            dets = model.detect(frame, args.conf, keep=keep)
            objects = tracker.update(dets)
            proc_ms = (time.monotonic() - t0) * 1000.0
            fps = 0.9 * fps + 0.1 * (1000.0 / max(proc_ms, 1.0)) if n else 1000.0 / max(proc_ms, 1.0)
            h, w = frame.shape[:2]
            msg = {"v": 1, "frame": n, "t": t_frame, "w": w, "h": h,
                   "fps": round(fps, 1), "proc_ms": round(proc_ms, 1),
                   "objects": [{"id": o["id"], "cls": o["cls"], "label": COCO[o["cls"]],
                                "conf": round(o["conf"], 2),
                                "x": round(o["box"][0] / w, 4), "y": round(o["box"][1] / h, 4),
                                "bw": round(o["box"][2] / w, 4), "bh": round(o["box"][3] / h, 4)}
                               for o in objects]}
            sock.sendto(json.dumps(msg, separators=(",", ":")).encode(), dest)
            if args.save:
                if writer is None:
                    writer = cv2.VideoWriter(args.save, cv2.VideoWriter_fourcc(*"mp4v"), src.fps or 10, (w, h))
                writer.write(draw(frame.copy(), objects))
            n += 1
            if n % 50 == 0:
                print("frame %d: %d objects, %.1f ms, %.1f fps" % (n, len(objects), proc_ms, fps), file=sys.stderr)
            if args.max_frames and n >= args.max_frames:
                break
    except (StopIteration, KeyboardInterrupt):
        pass
    finally:
        src.close()
        if writer:
            writer.release()
    print("detector: %d frames" % n, file=sys.stderr)


if __name__ == "__main__":
    main()
