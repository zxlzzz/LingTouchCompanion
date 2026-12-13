import ctypes as C
import json
from pathlib import Path

import numpy as np


class NativeProcessor:
    def __init__(self,height=.5,k=3):
        self.dll=C.CDLL(str(Path(__file__).resolve().parent/'.build/native/level_bridge.dll'))
        self.dll.level_error.restype=C.c_char_p
        self.dll.level_create.argtypes=[C.c_double,C.c_int]
        self.dll.level_create.restype=C.c_void_p
        self.dll.level_destroy.argtypes=[C.c_void_p]
        self.dll.level_destroy.restype=None
        self.dll.level_process.argtypes=[C.c_void_p,C.c_ulonglong,C.c_longlong,C.c_int,C.c_int,
            C.c_void_p,C.POINTER(C.c_double),C.c_longlong,C.POINTER(C.c_double)]
        self.dll.level_process.restype=C.c_char_p
        self.handle=self.dll.level_create(height,k)
        if not self.handle:
            raise RuntimeError(self.dll.level_error().decode('utf-8','replace'))

    def close(self):
        if self.handle:
            self.dll.level_destroy(self.handle)
            self.handle=None

    def process(self,depth,metadata,frame_id,frame_time_ns,imu_time_ns,level_from_camera):
        if not self.handle:
            raise RuntimeError('处理器已关闭')
        depth=np.ascontiguousarray(depth,dtype=np.uint16)
        if depth.ndim != 2 or not all(0 < n <= 2048 for n in depth.shape):
            raise ValueError('深度矩阵尺寸无效')
        distortion=metadata['distortion_k1_k2_p1_p2_k3']
        intrinsics=(C.c_double*9)(metadata['fx'],metadata['fy'],metadata['cx'],metadata['cy'],
            distortion[0],distortion[1],distortion[4],distortion[2],distortion[3])
        level=np.asarray(level_from_camera, dtype=np.float64)
        if level.shape != (3, 3):
            raise ValueError('需要 3×3 旋转矩阵')
        rotation=(C.c_double*9)(*level.ravel())
        output=self.dll.level_process(self.handle,frame_id,frame_time_ns,depth.shape[1],depth.shape[0],
            depth.ctypes.data,intrinsics,imu_time_ns,rotation)
        if not output:
            raise RuntimeError(self.dll.level_error().decode('utf-8','replace'))
        return json.loads(output.decode('utf-8'))
