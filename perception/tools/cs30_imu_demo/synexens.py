"""ctypes declarations for the Windows CS30 SDK used by sensors.py."""
import ctypes as C
from pathlib import Path

DEPTH, RGB, RES_640_480, RES_960_540, STREAM_RGBD = 2, 4, 2, 3, 7


class DeviceInfo(C.Structure):
    _pack_ = 1
    _fields_ = [('id', C.c_uint), ('kind', C.c_int), ('bus', C.c_uint),
                ('ports', C.c_uint*7), ('port_count', C.c_uint),
                ('address', C.c_uint), ('ip', C.c_uint)]


class FrameInfo(C.Structure):
    _pack_ = 1
    _fields_ = [('kind', C.c_int), ('height', C.c_int), ('width', C.c_int)]


class FrameData(C.Structure):
    _pack_ = 1
    _fields_ = [('count', C.c_int), ('frames', C.POINTER(FrameInfo)),
                ('buffer', C.c_void_p), ('size', C.c_int), ('timestamp', C.c_int64)]


class Calibration(C.Structure):
    _pack_ = 1
    _fields_ = [('fov', C.c_float*2), ('distortion', C.c_float*5),
                ('fx', C.c_float), ('fy', C.c_float), ('cx', C.c_float), ('cy', C.c_float),
                ('width', C.c_int), ('height', C.c_int),
                ('rotation_tof_to_rgb', C.c_float*9), ('translation_tof_to_rgb', C.c_float*3)]


def split_frames(data):
    if not data.buffer or not data.frames or not 1 <= data.count <= 4:
        raise RuntimeError('SDK 帧结构无效')
    offset = 0
    channels = {}
    for frame in data.frames[:data.count]:
        if frame.kind not in (1, 2, 3, 4, 6) or not (0 < frame.width <= 1920 and 0 < frame.height <= 1200):
            raise RuntimeError('SDK 帧类型或尺寸超出支持范围')
        size = frame.width*frame.height*2
        if offset+size > data.size or frame.kind in channels:
            raise RuntimeError('SDK 帧缓冲区长度或类型不一致')
        channels[frame.kind] = (frame.width, frame.height, C.string_at(data.buffer+offset, size))
        offset += size
    if offset != data.size:
        raise RuntimeError(f'SDK 帧缓冲区尺寸不匹配，预期 {offset}，实际 {data.size}')
    return channels


class Camera:
    def __init__(self, path):
        self.path = Path(path).resolve(strict=True)

    def _configure(self):
        i, u, p = C.c_int, C.c_uint, C.c_void_p
        signatures = {
            'InitSDK': [], 'UnInitSDK': [],
            'FindDevice': [C.POINTER(i), C.POINTER(DeviceInfo)],
            'OpenDevice': [C.POINTER(DeviceInfo)], 'CloseDevice': [u],
            'SetFrameResolution': [u, i, i], 'StartStreaming': [u, i], 'StopStreaming': [u],
            'GetIntric': [u, i, C.c_bool, C.POINTER(Calibration)],
            'GetLastFrameData': [u, C.POINTER(C.POINTER(FrameData))],
        }
        for name, args in signatures.items():
            fn = getattr(self.sdk, name)
            fn.argtypes, fn.restype = args, i

    def _call(self, name, *args):
        code = getattr(self.sdk, name)(*args)
        if code:
            raise RuntimeError(f'{name} 返回 SDK 错误 {code}')
