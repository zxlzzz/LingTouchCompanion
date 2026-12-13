"""CPU live diagnostic: calibrated IMU tilt -> native no-YOLO obstacle grid."""
import argparse
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import threading
import time
from urllib.parse import urlparse

import cv2 as cv
import numpy as np
from scipy.spatial.transform import Rotation

from level_calibration import HorizontalReference
from native_processor import NativeProcessor
from sensors import DepthCamera, Imu

ROOT = Path(__file__).resolve().parent


def jpg(image):
    ok, encoded = cv.imencode('.jpg', image, [cv.IMWRITE_JPEG_QUALITY, 90])
    if not ok:
        raise RuntimeError('JPEG encoding failed')
    return encoded.tobytes()


def depth_picture(depth):
    valid = (depth >= 100) & (depth <= 6000)
    scaled = np.uint8(np.clip((6000-depth.astype(float))/5900*255, 0, 255))
    image = cv.applyColorMap(scaled, cv.COLORMAP_TURBO)
    image[~valid] = 0
    return image


def make_rays(shape, metadata):
    height, width = shape
    matrix = np.array([[metadata['fx'],0,metadata['cx']],
                       [0,metadata['fy'],metadata['cy']],[0,0,1]],dtype=float)
    yy, xx = np.indices(shape, dtype=np.float32)
    pixels = np.stack([xx, yy], axis=-1).reshape(-1,1,2)
    normalized = cv.undistortPoints(pixels, matrix, np.asarray(metadata['distortion_k1_k2_p1_p2_k3']))
    return np.column_stack([normalized.reshape(-1,2), np.ones(height*width)]).astype(np.float32)


def corrected_depth(depth, rays, level, metadata, height_m):
    flat = depth.reshape(-1)
    valid = (flat >= 100) & (flat <= 6000)
    points = (rays[valid]*(flat[valid,None]*.001))@level.T
    corrected = np.full(depth.size, np.inf, dtype=np.float32)
    positive = points[:,2] > .1
    visible_points = points[positive]
    u = np.rint(visible_points[:,0]/visible_points[:,2]*metadata['fx']+metadata['cx']).astype(np.int32)
    v = np.rint(visible_points[:,1]/visible_points[:,2]*metadata['fy']+metadata['cy']).astype(np.int32)
    visible = (u >= 0)&(u < depth.shape[1])&(v >= 0)&(v < depth.shape[0])
    np.minimum.at(corrected, v[visible]*depth.shape[1]+u[visible], visible_points[visible,2]*1000)
    corrected[~np.isfinite(corrected)] = 0
    corrected = np.uint16(np.clip(corrected,0,65535)).reshape(depth.shape)
    heights = height_m-points[:,1]
    in_roi = (np.abs(points[:,0]) < 1.8)&(points[:,2] >= 1)&(points[:,2] < 3.4)
    roi_band = in_roi&(heights >= .15)&(heights < 2.4)
    stats = {'valid_depth_fraction': float(valid.mean()),
             'roi_pixels_before_filter': int(in_roi.sum()),
             'roi_height_candidates_before_filter': int(roi_band.sum()),
             'forward_m_percentiles': np.percentile(points[:,2],[10,50,90]).tolist() if len(points) else []}
    return corrected, stats


def fine_picture(fine):
    values = np.asarray(fine,dtype=np.uint8)
    image = np.full((24*15,36*15,3),255,dtype=np.uint8)
    for row,col in np.argwhere(values):
        cv.rectangle(image,(col*15,row*15),(col*15+14,row*15+14),(0,0,0),-1)
    for col in range(37):
        cv.line(image,(col*15,0),(col*15,359),(160,160,160) if col%4 else (0,0,0),1)
    for row in range(25):
        cv.line(image,(0,row*15),(539,row*15),(160,160,160) if row%4 else (0,0,0),1)
    return image


class Live:
    def __init__(self,reference,port,height):
        self.reference_path = reference
        saved = json.loads(reference.read_text(encoding='utf-8'))
        if not saved.get('mounting_direction_confirmed'):
            raise ValueError('需要完成安装轴向核对后的 mounted-reference.json')
        self.reference = HorizontalReference(Rotation.from_quat(saved['reference_world_from_imu_xyzw']),
            saved['samples'],saved['max_angular_spread_deg'],tilt_spread_deg=saved.get('max_tilt_spread_deg',0.))
        self.reference.set_mounting(saved['camera_from_imu'])
        self.port = port
        if not .1 <= height <= 3:
            raise ValueError('相机高度需要为 0.1–3 米')
        self.height = height
        self.k = 3
        self.running = True
        self.lock = threading.RLock()
        self.stop_event = threading.Event()
        self.history = deque(maxlen=1024)
        self.imu_count = 0
        self.state = {'ready': False,'error':'正在打开相机和 IMU','frames':0}
        self.images = {}
        self.raw = None
        self.metadata = None
        self.run = ROOT/'runs'/('live-'+datetime.now().strftime('%Y%m%d-%H%M%S'))
        self.run.mkdir(parents=True,exist_ok=False)
        (self.run/'reference.json').write_text(json.dumps(saved,ensure_ascii=False,indent=2),encoding='utf-8')
        self.worker = threading.Thread(target=self.loop,name='depth-and-grid',daemon=True)
        self.worker.start()

    def imu_loop(self,imu):
        try:
            while not self.stop_event.is_set():
                samples = imu.read()
                with self.lock:
                    self.history.extend(samples)
                    self.imu_count += len(samples)
        except Exception as error:
            with self.lock:
                self.stop_event.set()
                self.state.update(ready=False, error='IMU 接收失败：'+str(error))

    def snapshot(self):
        with self.lock:
            state = json.loads(json.dumps(self.state))
            state.update({'k':self.k,'height_m':self.height,'running':self.running,
                'imu_samples':self.imu_count,'run_directory':str(self.run),
                'reference_path':str(self.reference_path)})
            if state.get('ready') and 'obstacle_subblocks' in state:
                counts = np.asarray(state['obstacle_subblocks'])
                free = np.asarray(state['free_subblocks'])
                bits = counts >= self.k
                state['matrix'] = bits.astype(int).tolist()
                state['states'] = np.where(bits,1,np.where(free==16,0,2)).tolist()
                state['lit_dots'] = int(bits.sum())
                state['unknown_cells'] = int(np.count_nonzero(np.asarray(state['states'])==2))
            if not state.get('ready'):
                state.update(matrix=None, states=None, lit_dots=None)
            return state

    def configure(self,settings):
        with self.lock:
            if 'k' in settings:
                k = int(settings['k'])
                if not 1 <= k <= 16:
                    raise ValueError('K 需要为 1–16')
                self.k = k
            if 'height_m' in settings:
                height = float(settings['height_m'])
                if not np.isfinite(height) or not .1 <= height <= 3:
                    raise ValueError('相机高度需要为 0.1–3 米')
                if height != self.height:
                    self.height = height
                    self.state = {'ready':False,'error':'等待新高度下的一帧结果','frames':self.state.get('frames',0)}
            if 'running' in settings:
                self.running = bool(settings['running'])
        return self.snapshot()

    def loop(self):
        processor = None
        try:
            with Imu(self.port) as imu, DepthCamera() as camera:
                receiver = threading.Thread(target=self.imu_loop,args=(imu,),daemon=True)
                receiver.start()
                self.metadata = None
                rays = None
                sequence = 0
                processor_height = None
                last_fresh = time.monotonic()
                with (self.run/'frames.jsonl').open('w',encoding='utf-8',buffering=1) as log:
                    try:
                        while not self.stop_event.is_set():
                            started = time.monotonic()
                            with self.lock:
                                running, height = self.running, self.height
                            if not running:
                                self.stop_event.wait(.05)
                                continue
                            value = camera.read()
                            if value is None:
                                if time.monotonic()-last_fresh > 2:
                                    with self.lock:
                                        self.state.update({'ready':False,'error':'相机超过 2 秒没有新的深度帧'})
                                self.stop_event.wait(.02)
                                continue
                            last_fresh = time.monotonic()
                            stamp, depth, color = value
                            with self.lock:
                                history = list(self.history)
                            if not history:
                                self.stop_event.wait(.02)
                                continue
                            sample = min(history,key=lambda s:abs(s.time_ns-stamp))
                            skew = abs(sample.time_ns-stamp)/1e6
                            if skew > 100:
                                with self.lock:
                                    self.state.update({'ready':False,'error':f'IMU 数据过期，时间差 {skew:.0f} ms'})
                                self.stop_event.wait(.05)
                                continue
                            level, pitch, roll = self.reference.level(sample.euler_deg)
                            if processor is None or processor_height != height:
                                if processor:
                                    processor.close()
                                processor = NativeProcessor(height,3)
                                processor_height = height
                            if self.metadata is None:
                                self.metadata = camera.metadata(depth.shape)
                                rays = make_rays(depth.shape,self.metadata)
                                (self.run/'camera.json').write_text(json.dumps(self.metadata,indent=2),encoding='utf-8')
                            sequence += 1
                            result = processor.process(depth,self.metadata,sequence,stamp,sample.time_ns,level)
                            if not result['ready']:
                                raise RuntimeError(result['message'])
                            leveled, diagnostics = corrected_depth(depth,rays,level,self.metadata,height)
                            images = {'depth':jpg(depth_picture(depth)), 'level':jpg(depth_picture(leveled)),
                                      'fine':jpg(fine_picture(result['fine_obstacles']))}
                            if color:
                                width, image_height, raw = color
                                bgr = cv.cvtColor(np.frombuffer(raw,dtype=np.uint8).reshape(image_height,width,2),cv.COLOR_YUV2BGR_YUY2)
                                images['rgb'] = jpg(bgr)
                            state = {**result,**diagnostics,'frames':sequence,'ready':True,'error':'',
                                'pitch_down_deg':pitch,'roll_right_down_deg':roll,
                                'raw_imu_euler_deg':sample.euler_deg,'raw_imu_time_ns':sample.time_ns,
                                'level_from_camera':level.tolist(),'process_ms':(time.monotonic()-started)*1000,
                                'received_local':datetime.now().isoformat(timespec='seconds'),
                                'algorithm':'native_imu_depth_no_yolo_no_ground_fit',
                                'camera_height_m':height}
                            if diagnostics['roi_pixels_before_filter']==0:
                                state['observation_note'] = '当前深度没有覆盖前方 1–3.4 m 的目标区域，点阵空白不表示没有障碍。'
                            elif result['filtered_pixels']==0:
                                state['observation_note'] = '当前深度未通过有效性和邻域支持检查，目标区域未知。'
                            else:
                                state['observation_note'] = '点阵按有效深度证据生成；空心点可能未观测，不能据此判定可通行。'
                            with self.lock:
                                if height == self.height and not self.stop_event.is_set() and self.running:
                                    self.state,self.images,self.raw = state,images,depth
                            log.write(json.dumps(state,ensure_ascii=False)+'\n')
                            remaining = .5-(time.monotonic()-started)
                            if remaining > 0:
                                self.stop_event.wait(remaining)
                    finally:
                        self.stop_event.set()
                        receiver.join(timeout=2)
        except Exception as error:
            import traceback
            (self.run/'error.txt').write_text(traceback.format_exc(),encoding='utf-8')
            with self.lock:
                self.state.update({'ready':False,'error':str(error)})
        finally:
            if processor:
                processor.close()

    def save(self):
        with self.lock:
            state = self.snapshot()
            if not state.get('ready') or self.raw is None:
                raise ValueError('还没有可保存的完整深度/IMU 结果')
            images, raw = dict(self.images),self.raw
        folder = self.run/('snapshot-'+datetime.now().strftime('%H%M%S-%f'))
        folder.mkdir()
        (folder/'result.json').write_text(json.dumps(state,ensure_ascii=False,indent=2),encoding='utf-8')
        (folder/'matrix.json').write_text(json.dumps(state['matrix'],indent=2),encoding='utf-8')
        (folder/'depth.raw').write_bytes(raw.astype('<u2').tobytes())
        for name,data in images.items():
            (folder/(name+'.jpg')).write_bytes(data)
        return {'directory':str(folder)}


def serve(service,port):
    class Handler(BaseHTTPRequestHandler):
        def send(self,data,content_type='application/json; charset=utf-8',status=200):
            if not isinstance(data,bytes):
                data=json.dumps(data,ensure_ascii=False).encode('utf-8')
            self.send_response(status)
            self.send_header('Content-Type',content_type)
            self.send_header('Cache-Control','no-store')
            self.send_header('Content-Length',str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def valid_host(self):
            if self.headers.get('Host') == f'127.0.0.1:{port}':
                return True
            self.send({'error':'仅允许本机演示页操作'},status=403)
            return False

        def do_GET(self):
            if not self.valid_host():
                return
            path=urlparse(self.path).path
            if path=='/':
                self.send((ROOT/'live.html').read_bytes(),'text/html; charset=utf-8')
            elif path=='/state':
                self.send(service.snapshot())
            elif path=='/matrix.json':
                state=service.snapshot()
                if not state.get('ready'):
                    self.send({'error':'还没有完整帧'},status=409)
                else:
                    self.send(state['matrix'])
            elif path.startswith('/image/'):
                name=path.split('/')[-1]
                with service.lock:
                    picture=service.images.get(name)
                if picture:
                    self.send(picture,'image/jpeg')
                else:
                    self.send({'error':'等待图像'},status=404)
            else:
                self.send({'error':'不存在'},status=404)

        def do_POST(self):
            if not self.valid_host():
                return
            origin = self.headers.get('Origin')
            if origin and origin != f'http://127.0.0.1:{port}':
                self.send({'error':'仅允许本机演示页操作'},status=403)
                return
            try:
                length=int(self.headers.get('Content-Length','0'))
                if length<0 or length>4096:
                    raise ValueError('请求长度无效')
                body=json.loads(self.rfile.read(length) or b'{}')
                if self.path=='/configure':
                    self.send(service.configure(body))
                elif self.path=='/save':
                    self.send(service.save())
                elif self.path=='/shutdown':
                    self.send({'stopping':True})
                    service.stop_event.set()
                    threading.Thread(target=server.shutdown,daemon=True).start()
                else:
                    self.send({'error':'不存在'},status=404)
            except Exception as error:
                self.send({'error':str(error)},status=400)

        def log_message(self,*_):
            pass

    server=ThreadingHTTPServer(('127.0.0.1',port),Handler)
    server.daemon_threads=True
    try:
        server.serve_forever()
    finally:
        service.stop_event.set()
        service.worker.join(timeout=5)
        server.server_close()


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--reference',type=Path)
    parser.add_argument('--port',type=int,default=8787)
    parser.add_argument('--imu-port',default='COM8')
    parser.add_argument('--height',type=float,default=.5)
    args=parser.parse_args()
    reference=args.reference
    if reference is None:
        active = ROOT/'runs/active-reference.json'
        if not active.is_file():
            parser.error('请先运行 session.py horizontal 和 session.py down 生成标定，或通过 --reference 指定文件')
        reference=Path(json.loads(active.read_text(encoding='utf-8'))['reference_path'])
    service=Live(reference,args.imu_port,args.height)
    print(f'LIVE_URL http://127.0.0.1:{args.port}/',flush=True)
    print(f'LOG_DIRECTORY {service.run}',flush=True)
    serve(service,args.port)
