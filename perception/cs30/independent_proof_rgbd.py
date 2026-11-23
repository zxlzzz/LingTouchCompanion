"""Replay the captured CS30 VGA depth+color startup with generic libusb."""

import argparse
import collections
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import time

import cv2
import numpy as np

root = Path(__file__).resolve().parent
if packages := os.environ.get("CS30_USB_PACKAGES"):
    sys.path.insert(0, packages)
import usb.core
import usb.util
import usb.backend.libusb1 as u
import libusb_package

DEPTH_BYTES = 640 * 480 * 2
JPEG_SLOT_BYTES = 640 * 480
WIRE_FRAME_BYTES = DEPTH_BYTES + 4 + JPEG_SLOT_BYTES + 5

backend = libusb_package.get_libusb1_backend()
lib = u._lib


class Timeval(C.Structure):
    _fields_ = [("tv_sec", C.c_long), ("tv_usec", C.c_long)]


lib.libusb_handle_events_timeout.argtypes = [C.c_void_p, C.POINTER(Timeval)]
lib.libusb_handle_events_timeout.restype = C.c_int
sequence = json.loads((root / "startup_sequence_rgbd.json").read_text())


def modules():
    k = C.WinDLL("kernel32", use_last_error=True)
    mods = (C.c_void_p * 2048)()
    needed = C.c_ulong()
    k.GetCurrentProcess.restype = C.c_void_p
    proc = k.GetCurrentProcess()
    k.K32EnumProcessModules.argtypes = [C.c_void_p, C.c_void_p, C.c_ulong, C.c_void_p]
    k.K32GetModuleFileNameExW.argtypes = [
        C.c_void_p,
        C.c_void_p,
        C.c_wchar_p,
        C.c_ulong,
    ]
    if not k.K32EnumProcessModules(
        proc, mods, C.sizeof(mods), C.byref(needed)
    ) or needed.value > C.sizeof(mods):
        raise RuntimeError("Could not enumerate loaded DLLs")
    paths = []
    for m in mods[: needed.value // C.sizeof(C.c_void_p)]:
        s = C.create_unicode_buffer(32768)
        k.K32GetModuleFileNameExW(proc, m, s, len(s))
        paths.append(s.value)
    if any(
        x.lower().endswith(
            ("synexenssdk.dll", "csreconstruction2.0.dll", "sonixcamera.dll")
        )
        for x in paths
    ):
        raise RuntimeError("Manufacturer DLL loaded in independent process")
    return paths


class Capture:
    def __init__(self, path):
        self.path = path
        self.d = usb.core.find(idVendor=0x2207, idProduct=0x16, backend=backend)
        if self.d is None:
            raise RuntimeError("CS30 absent")
        self.events = (self.path / "events.jsonl").open("w", encoding="utf-8")
        self.allocs = []
        self.buffers = []
        self.parts = []
        self.fid = None
        self.samples = []
        self.times = []
        self.jpeg_sizes = []
        self.damaged = False
        self.measure_start = None
        self.usb_bytes = 0
        self.claimed = set()
        self.errs = collections.Counter()
        self.running = False
        self.pending = set()
        self.cb = u._libusb_transfer_cb_fn_p(self.callback)

    def log(self, kind, **kw):
        v = {"kind": kind, "time": time.perf_counter(), **kw}
        self.events.write(json.dumps(v) + "\n")
        self.events.flush()
        if kind in {"started", "stop_alt", "stop_error", "callback_error", "closed"}:
            print(v, flush=True)

    def finish(self):
        frame = b"".join(self.parts)
        self.parts.clear()
        if self.damaged or not frame or self.measure_start is None:
            return
        if len(frame) != WIRE_FRAME_BYTES:
            self.errs[f"incomplete_{len(frame)}"] += 1
            return
        size = struct.unpack_from("<I", frame, DEPTH_BYTES)[0]
        jpeg_start = DEPTH_BYTES + 4
        jpeg = frame[jpeg_start : jpeg_start + size]
        if (
            not 4 <= size <= JPEG_SLOT_BYTES
            or not jpeg.startswith(b"\xff\xd8")
            or not jpeg.endswith(b"\xff\xd9")
        ):
            self.errs["invalid_jpeg"] += 1
            return
        self.times.append(time.perf_counter())
        self.jpeg_sizes.append(size)
        if len(self.samples) < 4:
            self.samples.append((frame[:DEPTH_BYTES], jpeg))
        self.log("frame", i=len(self.times) - 1, length=len(frame), jpeg_bytes=size)

    def packet(self, b):
        if self.measure_start is not None:
            self.usb_bytes += len(b)
        if len(b) < 2:
            self.damaged = True
            return
        h, flags = b[:2]
        fid = flags & 1
        if self.fid is not None and self.fid != fid:
            self.finish()
            self.damaged = False
        self.fid = fid
        if not 2 <= h <= len(b) or flags & 0x40:
            self.errs["uvc_error"] += 1
            self.damaged = True
        elif not self.damaged:
            self.parts.append(b[h:])
        if flags & 2:
            self.finish()
            self.damaged = False

    def callback(self, t):
        self.pending.discard(C.addressof(t.contents))
        try:
            v = t.contents
            if v.status == 0:
                offset = 0
                for desc in u._get_iso_packet_list(v):
                    if desc.status == 0 and desc.actual_length:
                        self.packet(C.string_at(v.buffer + offset, desc.actual_length))
                    elif desc.status:
                        self.errs["packet_" + str(desc.status)] += 1
                        self.damaged = True
                    offset += desc.length
            elif v.status != 3:
                self.errs["transfer_" + str(v.status)] += 1
                self.damaged = True
            if self.running:
                r = lib.libusb_submit_transfer(t)
                if r:
                    self.errs["resubmit_" + str(r)] += 1
                else:
                    self.pending.add(C.addressof(t.contents))
        except Exception as e:
            self.log("callback_error", error=str(e))

    def queue(self, step):
        self.running = True
        handle = self.d._ctx.handle.handle
        for i in range(step["count"]):
            t = lib.libusb_alloc_transfer(32)
            buf = (C.c_ubyte * step["length"])()
            self.buffers.append(buf)
            self.allocs.append(t)
            lib.libusb_fill_iso_transfer(
                t,
                handle,
                step["endpoint"],
                C.cast(buf, C.POINTER(C.c_ubyte)),
                len(buf),
                step["packets"],
                self.cb,
                None,
                step["timeout"],
            )
            lib.libusb_set_iso_packet_lengths(t, step["length"] // step["packets"])
            r = lib.libusb_submit_transfer(t)
            if r:
                raise RuntimeError(("submit", r))
            self.pending.add(C.addressof(t.contents))
        self.log(
            "queue_iso",
            count=step["count"],
            packets=step["packets"],
            length=step["length"],
            endpoint=step["endpoint"],
        )

    def events_for(self, seconds):
        end = time.perf_counter() + seconds
        while time.perf_counter() < end:
            r = lib.libusb_handle_events_timeout(
                backend.ctx, C.byref(Timeval(0, 10000))
            )
            if r:
                raise RuntimeError(("events", r))

    def start(self):
        for step in sequence:
            if step["kind"] == "alt":
                i, a = step["interface"], step["alt"]
                usb.util.claim_interface(self.d, i)
                self.claimed.add(i)
                self.log("alt_submit", interface=i, alt=a)
                self.d.set_interface_altsetting(interface=i, alternate_setting=a)
                self.log("alt_complete", interface=i, alt=a)
            elif step["kind"] == "queue_iso":
                self.queue(step)
            elif step["kind"] == "control":
                if delay := step.get("event_delay_before_ms"):
                    self.events_for(delay / 1000)
                rt, req, val, idx, n = struct.unpack("<BBHHH", bytes(step["setup"]))
                data = n if rt & 128 else bytes(step["data"])
                self.log(
                    "control_submit",
                    setup=step["setup"],
                    data=bytes(data).hex() if not isinstance(data, int) else data,
                )
                t = time.perf_counter()
                r = self.d.ctrl_transfer(rt, req, val, idx, data, timeout=15000)
                self.log(
                    "control_complete",
                    setup=step["setup"],
                    elapsed_ms=(time.perf_counter() - t) * 1000,
                    result=bytes(r).hex() if rt & 128 else int(r),
                )
        self.log("started", usb_speed=self.d.speed)

    def close(self):
        self.running = False
        failures = []
        try:
            for t in self.allocs:
                if C.addressof(t.contents) in self.pending:
                    lib.libusb_cancel_transfer(t)
            end = time.perf_counter() + 3
            while self.pending and time.perf_counter() < end:
                self.events_for(0.01)
            if self.pending:
                failures.append(f"{len(self.pending)} transfers still pending")
        finally:
            for i in sorted(self.claimed, reverse=True):
                try:
                    self.d.set_interface_altsetting(interface=i, alternate_setting=0)
                    self.log("stop_alt", interface=i, alt=0)
                except Exception as e:
                    failures.append(f"interface {i}: {e}")
                    self.log("stop_error", interface=i, error=str(e))
            for t in self.allocs:
                if C.addressof(t.contents) not in self.pending:
                    lib.libusb_free_transfer(t)
            usb.util.dispose_resources(self.d)
            self.log("closed")
        if failures:
            raise RuntimeError(", ".join(failures))

    def measure(self, seconds):
        self.events_for(1.0)
        self.parts.clear()
        self.damaged = True  # Discard the remainder of any frame already in flight.
        self.measure_begin = self.measure_start = time.perf_counter()
        self.events_for(seconds)
        self.measure_end = time.perf_counter()
        self.measure_start = None

    def save(self, dlls):
        samples = []
        for i, (depth, jpeg) in enumerate(self.samples):
            stem = self.path / f"pair_{i:03}"
            stem.with_suffix(".depth.raw").write_bytes(depth)
            stem.with_suffix(".jpg").write_bytes(jpeg)
            image = cv2.imdecode(np.frombuffer(jpeg, np.uint8), cv2.IMREAD_COLOR)
            if image is None or image.shape != (480, 640, 3):
                raise RuntimeError(f"Invalid VGA JPEG at pair {i}")
            ok, png = cv2.imencode(".png", image)
            if not ok:
                raise RuntimeError(f"PNG encode failed at pair {i}")
            stem.with_suffix(".png").write_bytes(png.tobytes())
            samples.append(
                dict(
                    pair=i,
                    jpeg_bytes=len(jpeg),
                    depth_valid_pixels=int(
                        np.count_nonzero(np.frombuffer(depth, "<u2") > 10)
                    ),
                    depth_sha256=hashlib.sha256(depth).hexdigest(),
                    jpeg_sha256=hashlib.sha256(jpeg).hexdigest(),
                )
            )
        fps = (
            (len(self.times) - 1) / (self.times[-1] - self.times[0])
            if len(self.times) > 1
            else 0
        )
        elapsed = self.measure_end - self.measure_begin
        result = dict(
            pairs=len(self.times),
            depth_fps=fps,
            color_fps=fps,
            measurement_seconds=elapsed,
            iso_bytes=self.usb_bytes,
            iso_MBps=self.usb_bytes / elapsed / 1e6,
            jpeg_sizes=self.jpeg_sizes,
            frame_times=self.times,
            errors=dict(self.errs),
            samples=samples,
        )
        (self.path / "modules.txt").write_text("\n".join(dlls), encoding="utf-8")
        (self.path / "result.json").write_text(
            json.dumps(result, indent=2) + "\n", encoding="utf-8"
        )
        if len(samples) < 3 or not all(x["depth_valid_pixels"] for x in samples):
            raise RuntimeError(
                f"Expected at least three complete depth+color pairs. See {self.path}"
            )
        return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=float, default=10)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.seconds <= 0:
        parser.error("--seconds must be positive")
    path = (
        args.output
        or root / "capture_runs" / time.strftime("%Y%m%d_%H%M%S") / "independent"
    )
    path.mkdir(parents=True)
    modules()
    cap = Capture(path)
    try:
        cap.start()
        cap.measure(args.seconds)
    finally:
        try:
            cap.close()
        finally:
            cap.events.close()
    result = cap.save(modules())
    print(
        f"{path}: {result['pairs']} pairs, {result['depth_fps']:.2f} fps, {result['iso_MBps']:.2f} MB/s"
    )


if __name__ == "__main__":
    main()
