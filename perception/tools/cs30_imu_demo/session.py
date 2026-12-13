"""Preflight never treats the current device pose as a horizontal reference."""
import argparse
from dataclasses import asdict
from datetime import datetime
import json
from pathlib import Path
import sys
import time

import numpy as np

from sensors import Imu, ImuSample, DepthCamera
from level_calibration import HorizontalReference


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    parser = argparse.ArgumentParser()
    parser.add_argument('action', choices=['preflight', 'horizontal', 'down'])
    parser.add_argument('--port', default='COM8')
    parser.add_argument('--reuse-samples', type=Path)
    parser.add_argument('--reference', type=Path)
    args = parser.parse_args()
    run = Path(__file__).resolve().parent/'runs'/datetime.now().strftime('%Y%m%d-%H%M%S')
    run.mkdir(parents=True, exist_ok=False)
    if args.action in ('horizontal', 'down'):
        if args.action == 'down' and not args.reference:
            parser.error('down requires --reference pointing to the horizontal baseline')
        if args.reuse_samples:
            samples = [ImuSample(**s) for s in json.loads(args.reuse_samples.read_text(encoding='utf-8'))]
        else:
            with Imu(args.port) as imu:
                samples = imu.collect(3.)
        (run/'imu-samples.json').write_text(json.dumps([asdict(s) for s in samples], indent=2), encoding='utf-8')
        if samples:
            from scipy.spatial.transform import Rotation
            rotations = Rotation.from_euler('xyz', [s.euler_deg for s in samples], degrees=True)
            up = rotations.inv().apply(np.tile([0., 0., 1.], (len(samples), 1)))
            average_up = up.mean(axis=0)
            average_up /= np.linalg.norm(average_up)
            gyro = np.asarray([s.gyro_dps for s in samples])
            perpendicular_gyro = gyro-(gyro*up).sum(axis=1, keepdims=True)*up
            diagnostics = {'samples': len(samples),
                'euler_first_deg': samples[0].euler_deg, 'euler_last_deg': samples[-1].euler_deg,
                'max_rotation_from_mean_deg': float(np.rad2deg((rotations.mean().inv()*rotations).magnitude()).max()),
                'max_tilt_from_mean_deg': float(np.rad2deg(np.arccos(np.clip(up@average_up, -1, 1))).max()),
                'max_gyro_norm_dps': float(np.linalg.norm(gyro,axis=1).max()),
                'max_tilt_gyro_norm_dps': float(np.linalg.norm(perpendicular_gyro,axis=1).max()),
                'max_accel_norm_error_g': float(np.abs(np.linalg.norm([s.accel_g for s in samples],axis=1)-1).max())}
            (run/'stability.json').write_text(json.dumps(diagnostics,indent=2),encoding='utf-8')
            print(json.dumps(diagnostics,indent=2),flush=True)
        measured = HorizontalReference.capture(samples)
        reference = measured
        if args.action == 'down':
            from scipy.spatial.transform import Rotation
            saved = json.loads(args.reference.read_text(encoding='utf-8'))
            reference = HorizontalReference(Rotation.from_quat(saved['reference_world_from_imu_xyzw']),
                saved['samples'], saved['max_angular_spread_deg'], tilt_spread_deg=saved.get('max_tilt_spread_deg',0.))
            reference.infer_mounting_from_down_pose(measured.world_from_imu0.as_euler('xyz', degrees=True))
        output = reference.to_dict()
        output['raw_samples'] = [asdict(s) for s in samples]
        output['mounting_direction_confirmed'] = args.action == 'down'
        output['reference_euler_deg'] = reference.world_from_imu0.as_euler('xyz', degrees=True).tolist()
        output['source_samples_path'] = str(args.reuse_samples.resolve() if args.reuse_samples else run/'imu-samples.json')
        if args.action == 'down':
            output['horizontal_reference_path'] = str(args.reference.resolve())
            _, output['verified_pitch_down_deg'], output['verified_roll_right_down_deg'] = reference.level(
                measured.world_from_imu0.as_euler('xyz', degrees=True))
        name = 'mounted-reference.json' if args.action == 'down' else 'horizontal-reference.json'
        path = run/name
        path.write_text(json.dumps(output, ensure_ascii=False, indent=2), encoding='utf-8')
        (run.parent/'active-reference.json').write_text(json.dumps({'reference_path':str(path),
            'mounting_direction_confirmed':output['mounting_direction_confirmed']},indent=2),encoding='utf-8')
        print(json.dumps({k:v for k,v in output.items() if k!='raw_samples'},ensure_ascii=False,indent=2))
        print('REFERENCE_SAVED', path)
        return
    with Imu(args.port) as imu, DepthCamera() as camera:
        deadline = time.monotonic()+4
        samples, frames, last = [], 0, None
        while time.monotonic() < deadline:
            samples.extend(imu.read())
            value = camera.read()
            if value:
                last = value
                frames += 1
        if len(samples) < 5 or last is None:
            raise RuntimeError(f'预检失败：IMU样本={len(samples)}，相机帧={frames}')
        stamp, depth, color = last
        valid = (depth >= 100) & (depth <= 6000)
        info = {'mode': 'preflight_only_no_horizontal_calibration', 'imu_port': args.port,
                'imu_samples': len(samples), 'imu_span_s': (samples[-1].time_ns-samples[0].time_ns)/1e9,
                'last_imu': asdict(samples[-1]), 'camera_polls_with_frame': frames,
                'camera': camera.metadata(depth.shape), 'rgb_available': color is not None,
                'valid_depth_fraction_0_1_to_6m': float(valid.mean()),
                'depth_mm_percentiles': np.percentile(depth[valid], [10, 50, 90]).tolist() if valid.any() else [],
                'last_camera_imu_skew_ms': abs(stamp-samples[-1].time_ns)/1e6,
                'reference_saved': False}
    (run/'preflight.json').write_text(json.dumps(info,ensure_ascii=False,indent=2),encoding='utf-8')
    print(json.dumps(info,ensure_ascii=False,indent=2))
    print('PREFLIGHT_OK', run/'preflight.json')


if __name__ == '__main__':
    main()
