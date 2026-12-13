import json
from pathlib import Path
import time
import threading
import unittest
import numpy as np

from live import Live, corrected_depth, make_rays
from native_processor import NativeProcessor

META = {'fx':60.,'fy':60.,'cx':39.5,'cy':29.5,
        'distortion_k1_k2_p1_p2_k3':[0.,0.,0.,0.,0.]}


class NativePipelineTests(unittest.TestCase):
    def test_lost_input_does_not_reexport_previous_grid(self):
        service = Live.__new__(Live)
        service.lock = threading.RLock()
        service.state = {'ready':False, 'obstacle_subblocks':[[5]], 'matrix':[[1]], 'states':[[1]]}
        service.k, service.height, service.running = 3, .5, True
        service.imu_count, service.run, service.reference_path = 0, Path('.'), Path('.')
        state = service.snapshot()
        self.assertIsNone(state['matrix'])
        self.assertIsNone(state['states'])

    def test_real_frame_matches_recorded_fine_and_coarse_grids(self):
        scene = Path(__file__).resolve().parents[2] / 'tests/imu_depth/fixtures/2026-12-05-pc-rig/scene'
        meta = json.loads((scene / 'camera.json').read_text(encoding='utf-8'))
        recorded = json.loads((scene / 'frame.json').read_text(encoding='utf-8'))
        width, height = meta['actual_depth_size']
        depth = np.fromfile(scene / 'depth.raw', dtype='<u2').reshape(height, width)
        processor = NativeProcessor(recorded['camera_height_m'], recorded['k'])
        self.addCleanup(processor.close)
        result = processor.process(depth, meta, recorded['frame_id'], recorded['capture_time_ns'],
                                   recorded['raw_imu_time_ns'], recorded['level_from_camera'])
        self.assertTrue(result['ready'])
        for key in ('fine_obstacles', 'obstacle_subblocks', 'matrix', 'states'):
            self.assertEqual(result[key], recorded[key], key)

    def test_observed_wall_produces_obstacle_evidence(self):
        processor = NativeProcessor(.5,3)
        stamp = time.monotonic_ns()
        try:
            result = processor.process(np.full((60,80),2000,dtype=np.uint16),META,1,stamp,stamp,np.eye(3))
            self.assertTrue(result['ready'])
            self.assertEqual(np.asarray(result['matrix']).shape,(6,9))
            self.assertGreater(np.sum(result['obstacle_subblocks']),0)
            self.assertGreater(np.sum(result['matrix']),0)
        finally:
            processor.close()

    def test_invalid_depth_remains_unknown(self):
        processor = NativeProcessor(.5,3)
        stamp = time.monotonic_ns()
        try:
            result = processor.process(np.zeros((60,80),dtype=np.uint16),META,1,stamp,stamp,np.eye(3))
            self.assertTrue(result['ready'])
            self.assertEqual(np.sum(result['matrix']),0)
            self.assertTrue(np.all(np.asarray(result['states'])==2))
        finally:
            processor.close()

    def test_stale_attitude_cannot_produce_export(self):
        processor = NativeProcessor(.5,3)
        stamp = time.monotonic_ns()
        try:
            result = processor.process(np.full((60,80),2000,dtype=np.uint16),META,1,stamp,stamp-300_000_000,np.eye(3))
            self.assertFalse(result['ready'])
            self.assertIsNone(result['matrix'])
        finally:
            processor.close()

    def test_identity_depth_reprojection_keeps_measurements(self):
        depth = np.full((60,80),2000,dtype=np.uint16)
        rays = make_rays(depth.shape,META)
        image, stats = corrected_depth(depth,rays,np.eye(3),META,.5)
        np.testing.assert_array_equal(image,depth)
        self.assertEqual(stats['valid_depth_fraction'],1.)
        self.assertGreater(stats['roi_pixels_before_filter'],0)


if __name__=='__main__':
    unittest.main(verbosity=2)
