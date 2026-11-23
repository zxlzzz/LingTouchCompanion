"""CS30 实时预览和录制同帧彩色、深度。

窗口左边彩色、右边深度。窗口内左键开始录制，右键停止。空格存单张，Q 或 Esc 退出。
每段录制在 capture_runs/<时间>/preview/recording_001/ 下保存帧对和 frames.jsonl。
深度是 640×480 uint16 小端毫米。elapsed_ns 是从开始录制到收齐该帧的单调时钟时间。
取流用的是 independent_proof_rgbd.py 里同一套免 SDK 流程。

    $env:CS30_USB_PACKAGES = "$HOME/Desktop/cs30_feasibility/packages"
    & D:/anaconda/envs/LING/python.exe -B perception/cs30/capture_preview.py
"""
import json
import time

import cv2
import numpy as np

import independent_proof_rgbd as rgbd


class PreviewCapture(rgbd.Capture):
    def __init__(self, path):
        super().__init__(path)
        self.latest = None
        self.frame_batch = []

    def finish(self):
        before = len(self.times)
        self.samples = []  # 不攒样本，只留最新一对
        super().finish()
        if len(self.times) > before and self.samples:
            self.latest = self.samples[-1]
            self.frame_batch.append((self.times[-1], *self.latest))
        self.times = self.times[-2:]
        self.jpeg_sizes = self.jpeg_sizes[-2:]


class Recording:
    def __init__(self, path):
        self.path = path
        self.path.mkdir()
        self.index = (path / "frames.jsonl").open("w", encoding="utf-8")
        self.started = time.perf_counter()
        self.count = 0

    def save_batch(self, frames):
        for received_at, depth_bytes, jpeg in frames:
            stem = self.path / f"frame_{self.count:06}"
            color_path = stem.with_suffix(".jpg")
            depth_path = stem.with_suffix(".depth.raw")
            color_path.write_bytes(jpeg)
            depth_path.write_bytes(depth_bytes)
            self.index.write(json.dumps({
                "frame": self.count,
                "elapsed_ns": round((received_at - self.started) * 1_000_000_000),
                "color": color_path.name,
                "depth": depth_path.name,
            }) + "\n")
            self.count += 1
        if frames:
            self.index.flush()

    def stop(self):
        self.index.close()
        print(f"{self.path}: recorded {self.count} RGB-D frames", flush=True)


def main():
    path = rgbd.root / "capture_runs" / time.strftime("%Y%m%d_%H%M%S") / "preview"
    path.mkdir(parents=True)
    cap = PreviewCapture(path)
    saved = 0
    recording = None
    recording_number = 0
    last_recorded = None
    clicks = []
    window = "CS30"

    def on_mouse(event, _x, _y, _flags, _param):
        if event in (cv2.EVENT_LBUTTONDOWN, cv2.EVENT_RBUTTONDOWN):
            clicks.append(event)

    try:
        cv2.namedWindow(window)
        cv2.setMouseCallback(window, on_mouse)
        cap.start()
        cap.events_for(1.0)
        cap.parts.clear()
        cap.damaged = True
        cap.measure_begin = cap.measure_start = time.perf_counter()
        while True:
            cap.events_for(0.05)
            if recording is not None:
                recording.save_batch(cap.frame_batch)
            cap.frame_batch.clear()
            pair = cap.latest
            if pair is not None:
                depth_bytes, jpeg = pair
                color = cv2.imdecode(np.frombuffer(jpeg, np.uint8), cv2.IMREAD_COLOR)
                depth = np.frombuffer(depth_bytes, "<u2").reshape(480, 640)
                gray = np.clip(depth.astype(np.float32) / 4000.0, 0, 1)
                vis = cv2.applyColorMap((255 * (1 - gray)).astype(np.uint8), cv2.COLORMAP_JET)
                vis[depth == 0] = 0
                center = int(depth[240, 320])
                view = np.hstack([color, vis])
                if recording is not None:
                    status = f"REC {recording.count} frames   RIGHT CLICK: stop"
                    status_color = (0, 0, 255)
                else:
                    status = "LEFT CLICK: record"
                    if last_recorded is not None:
                        status += f"   recorded {last_recorded} frames"
                    status_color = (0, 255, 0)
                cv2.putText(view, status, (10, 24), cv2.FONT_HERSHEY_SIMPLEX, 0.6, status_color, 2)
                cv2.putText(view, f"shots {saved}   center {center} mm   SPACE=shot  Q=quit", (10, 49),
                            cv2.FONT_HERSHEY_SIMPLEX, 0.55, (0, 255, 0), 2)
                cv2.imshow(window, view)
            key = cv2.waitKey(1) & 0xFF
            if key in (ord("q"), 27) or cv2.getWindowProperty(window, cv2.WND_PROP_VISIBLE) < 1:
                break
            for click in clicks:
                if click == cv2.EVENT_LBUTTONDOWN and recording is None:
                    recording_number += 1
                    recording = Recording(path / f"recording_{recording_number:03}")
                elif click == cv2.EVENT_RBUTTONDOWN and recording is not None:
                    last_recorded = recording.count
                    recording.stop()
                    recording = None
            clicks.clear()
            if key == ord(" ") and pair is not None:
                stem = path / f"shot_{saved:03}"
                stem.with_suffix(".jpg").write_bytes(jpeg)
                stem.with_suffix(".depth.raw").write_bytes(depth_bytes)
                saved += 1
    finally:
        try:
            if recording is not None:
                recording.stop()
        finally:
            try:
                cap.close()
            finally:
                cap.events.close()
                cv2.destroyAllWindows()
    print(f"{path}: saved {saved} pairs")


if __name__ == "__main__":
    main()
