"""Local CS30 native-depth / Wit 55 61 inputs; no registration or inference."""
from dataclasses import dataclass
from hashlib import blake2s
import ctypes as C
import os
from pathlib import Path
import struct
import time

import numpy as np
import serial

from synexens import Camera, Calibration, DeviceInfo, FrameData, split_frames, DEPTH, RGB, STREAM_RGBD


@dataclass(frozen=True)
class ImuSample:
    time_ns: int
    accel_g: tuple
    gyro_dps: tuple
    euler_deg: tuple


class Imu:
    def __init__(self, port='COM8'):
        self.port = port
        self.buffer = bytearray()

    def __enter__(self):
        self.serial = serial.Serial(port=None, baudrate=115200, timeout=.03)
        self.serial.dtr = False
        self.serial.rts = False
        self.serial.port = self.port
        self.serial.open()
        return self

    def __exit__(self, *_):
        self.serial.close()

    def read(self):
        self.buffer.extend(self.serial.read(max(1, min(self.serial.in_waiting, 8192))))
        received_ns = time.monotonic_ns()
        samples = []
        while len(self.buffer) >= 20:
            if self.buffer[0] != 0x55 or self.buffer[1] not in (0x61, 0x71):
                del self.buffer[0]
                continue
            packet = bytes(self.buffer[:20])
            del self.buffer[:20]
            if packet[1] != 0x61:
                continue
            values = struct.unpack_from('<9h', packet, 2)
            samples.append(ImuSample(received_ns,
                tuple(v*16/32768 for v in values[:3]),
                tuple(v*2000/32768 for v in values[3:6]),
                tuple(v*180/32768 for v in values[6:])))
        return samples

    def collect(self, seconds):
        samples = []
        deadline = time.monotonic()+seconds
        while time.monotonic() < deadline:
            samples.extend(self.read())
        return samples


class DepthCamera:
    def __enter__(self):
        sdk = os.environ.get('SYNEXENS_SDK_DLL')
        if not sdk or not Path(sdk).is_absolute():
            raise ValueError('请将 SYNEXENS_SDK_DLL 设为 SynexensSDK.dll 的绝对路径')
        self.camera = Camera(sdk)
        self.dll_folder = os.add_dll_directory(str(self.camera.path.parent))
        self.initialized = self.opened = self.streaming = False
        try:
            self.camera.sdk = C.CDLL(str(self.camera.path))
            self.camera._configure()
            self.camera._call('InitSDK')
            self.initialized = True
            count = C.c_int()
            self.camera._call('FindDevice', C.byref(count), None)
            if count.value != 1:
                raise RuntimeError(f'CS30 count={count.value}; expected exactly one camera')
            devices = (DeviceInfo*count.value)()
            self.camera._call('FindDevice', C.byref(count), devices)
            self.camera.id = devices[0].id
            self.camera._call('OpenDevice', C.byref(devices[0]))
            self.opened = True
            self.camera._call('SetFrameResolution', self.camera.id, DEPTH, 2)
            self.camera._call('SetFrameResolution', self.camera.id, RGB, 3)
            self.calibration = Calibration()
            self.camera._call('GetIntric', self.camera.id, 2, False, C.byref(self.calibration))
            self.camera._call('StartStreaming', self.camera.id, STREAM_RGBD)
            self.streaming = True
            self.previous_digest = None
            return self
        except BaseException:
            self.__exit__()
            raise

    def read(self):
        frame = C.POINTER(FrameData)()
        code = self.camera.sdk.GetLastFrameData(self.camera.id, C.byref(frame))
        if code == 20 or (code == 0 and not frame):
            return None
        if code:
            raise RuntimeError(f'CS30 GetLastFrameData returned {code}')
        stamp = time.monotonic_ns()
        channels = split_frames(frame.contents)
        if DEPTH not in channels:
            return None
        width, height, raw = channels[DEPTH]
        digest = blake2s(raw).digest()
        if digest == self.previous_digest:
            return None
        self.previous_digest = digest
        depth = np.frombuffer(raw, dtype='<u2').reshape(height, width).copy()
        return stamp, depth, channels.get(RGB)

    def metadata(self, shape):
        cal = self.calibration
        return {'actual_depth_size': [shape[1], shape[0]],
                'sdk_calibration_size': [cal.width, cal.height],
                'fx': cal.fx, 'fy': cal.fy, 'cx': cal.cx, 'cy': cal.cy,
                'distortion_k1_k2_p1_p2_k3': list(cal.distortion),
                'dimension_inferred': [cal.width, cal.height] != [shape[1], shape[0]],
                'depth_unit': 'millimeter', 'depth_meaning': 'optical_z_assumed',
                'freshness': 'changed native depth payload; SDK hardware frame counter unverified',
                'time_source': 'host_monotonic_receipt'}

    def __exit__(self, *_):
        try:
            if self.streaming:
                self.camera.sdk.StopStreaming(self.camera.id)
        finally:
            try:
                if self.opened:
                    self.camera.sdk.CloseDevice(self.camera.id)
            finally:
                if self.initialized:
                    self.camera.sdk.UnInitSDK()
                self.dll_folder.close()
