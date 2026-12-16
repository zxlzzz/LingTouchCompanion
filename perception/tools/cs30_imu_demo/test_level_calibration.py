import unittest
import numpy as np
from scipy.spatial.transform import Rotation

from level_calibration import HorizontalReference
from sensors import ImuSample


class CalibrationTests(unittest.TestCase):
    def setUp(self):
        self.mount = Rotation.from_euler('xyz', [23, -17, 42], degrees=True).as_matrix()
        self.world_camera0 = np.array([[1., 0, 0], [0, 0, 1], [0, -1, 0]])
        self.initial = Rotation.from_matrix(self.world_camera0@self.mount)
        self.reference = HorizontalReference(self.initial, 30, 0.)
        self.reference.set_mounting(self.mount)

    def imu_angles(self, camera_relative):
        return Rotation.from_matrix(self.world_camera0@camera_relative@self.mount).as_euler('xyz', degrees=True)

    def test_reference_is_zero_for_arbitrary_mounting(self):
        matrix, pitch, roll = self.reference.level(self.initial.as_euler('xyz', degrees=True))
        np.testing.assert_allclose(matrix, np.eye(3), atol=1e-12)
        self.assertAlmostEqual(pitch, 0)
        self.assertAlmostEqual(roll, 0)

    def test_downward_pitch_corrects_point_coordinates(self):
        pose = Rotation.from_euler('x', -20, degrees=True).as_matrix()
        matrix, pitch, roll = self.reference.level(self.imu_angles(pose))
        self.assertAlmostEqual(pitch, 20)
        self.assertAlmostEqual(roll, 0)
        point_in_level = np.array([.2, .3, 2.])
        np.testing.assert_allclose(matrix@(pose.T@point_in_level), point_in_level, atol=1e-12)

    def test_current_horizontal_heading_is_removed(self):
        tilt = Rotation.from_euler('x', -18, degrees=True)*Rotation.from_euler('z', 12, degrees=True)
        without = self.reference.level(self.imu_angles(tilt.as_matrix()))
        turned = Rotation.from_euler('y', 167, degrees=True)*tilt
        with_yaw = self.reference.level(self.imu_angles(turned.as_matrix()))
        np.testing.assert_allclose(with_yaw[0], without[0], atol=1e-12)
        self.assertAlmostEqual(with_yaw[1], 18)
        self.assertAlmostEqual(with_yaw[2], 12)

    def test_one_controlled_nod_determines_mounting(self):
        blank = HorizontalReference(self.initial, 30, 0.)
        pose = Rotation.from_euler('x', -17, degrees=True).as_matrix()
        blank.infer_mounting_from_down_pose(self.imu_angles(pose))
        np.testing.assert_allclose(blank.camera_from_imu, self.mount, atol=1e-12)

    def test_larger_controlled_nod_also_determines_mounting(self):
        blank = HorizontalReference(self.initial, 30, 0.)
        pose = Rotation.from_euler('x', -42, degrees=True).as_matrix()
        blank.infer_mounting_from_down_pose(self.imu_angles(pose))
        np.testing.assert_allclose(blank.camera_from_imu, self.mount, atol=1e-12)

    def test_reference_average_handles_yaw_wrap(self):
        samples = [ImuSample(1_000_000_000+i*100_000_000, (0, 0, 1), (0, 0, 0),
                   (0, 0, 179.9 if i%2 else -179.9)) for i in range(30)]
        reference = HorizontalReference.capture(samples)
        self.assertLess(reference.angular_spread_deg, .11)

    def test_unconfirmed_axes_and_moving_reference_are_rejected(self):
        blank = HorizontalReference(self.initial, 30, 0.)
        with self.assertRaises(ValueError):
            blank.level([0, 0, 0])
        samples = [ImuSample(1_000_000_000+i*100_000_000, (0, 0, 1), (10, 0, 0),
                   (i, 0, 0)) for i in range(30)]
        with self.assertRaises(ValueError):
            HorizontalReference.capture(samples)

    def test_reference_accepts_horizontal_turning_without_tilt(self):
        samples = [ImuSample(1_000_000_000+i*100_000_000, (0, 0, 1), (0, 0, 6),
                   (0, 0, 160+i*.6)) for i in range(30)]
        reference = HorizontalReference.capture(samples)
        self.assertLess(reference.tilt_spread_deg, 1e-5)
        self.assertGreater(reference.angular_spread_deg, 5)

    def test_small_tilt_with_fast_transverse_motion_is_rejected(self):
        samples = [ImuSample(1_000_000_000+i*100_000_000, (0, 0, 1), (6, 0, 0),
                   (0, 0, 0)) for i in range(30)]
        with self.assertRaises(ValueError):
            HorizontalReference.capture(samples)


if __name__ == '__main__':
    unittest.main(verbosity=2)
