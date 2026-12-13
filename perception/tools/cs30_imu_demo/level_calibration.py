"""Horizontal reference and camera-relative tilt, with explicit mounting axes."""
from dataclasses import dataclass
import numpy as np
from scipy.spatial.transform import Rotation


def attitude(euler_deg):
    # Wit convention shared with the team's native decoder: Rz*Ry*Rx.
    return Rotation.from_euler('xyz', euler_deg, degrees=True)


@dataclass
class HorizontalReference:
    world_from_imu0: Rotation
    samples: int
    angular_spread_deg: float
    camera_from_imu: np.ndarray | None = None
    tilt_spread_deg: float = 0.

    @classmethod
    def capture(cls, samples):
        if len(samples) < 15 or samples[-1].time_ns-samples[0].time_ns < 1_500_000_000:
            raise ValueError('水平基准需要至少 1.5 秒、15 个有效 IMU 样本')
        rotations = attitude(np.asarray([s.euler_deg for s in samples]))
        center = rotations.mean()
        spread = np.rad2deg((center.inv()*rotations).magnitude())
        accel = np.asarray([s.accel_g for s in samples])
        gyro = np.asarray([s.gyro_dps for s in samples])
        # Horizontal turning is irrelevant to this application. Test the
        # world-up direction in IMU coordinates and only transverse gyro.
        up = rotations.inv().apply(np.tile([0., 0., 1.], (len(samples), 1)))
        mean_up = up.mean(axis=0)
        mean_up /= np.linalg.norm(mean_up)
        tilt_spread = np.rad2deg(np.arccos(np.clip(up@mean_up, -1., 1.)))
        tilt_gyro = gyro-(gyro*up).sum(axis=1, keepdims=True)*up
        if tilt_spread.max() > .8 or np.max(np.linalg.norm(tilt_gyro, axis=1)) > 3:
            raise ValueError('基准采样时发生转动，请保持相机水平静止')
        if np.max(np.abs(np.linalg.norm(accel, axis=1)-1)) > .20:
            raise ValueError('基准采样加速度不稳定，请放稳支架')
        return cls(center, len(samples), float(spread.max()), tilt_spread_deg=float(tilt_spread.max()))

    def set_mounting(self, camera_from_imu):
        matrix = np.asarray(camera_from_imu, dtype=float)
        if matrix.shape != (3, 3) or not np.allclose(matrix@matrix.T, np.eye(3), atol=1e-6) or not np.isclose(np.linalg.det(matrix), 1):
            raise ValueError('IMU 到相机必须是右手正交旋转矩阵')
        self.camera_from_imu = matrix

    def infer_mounting_from_down_pose(self, euler_deg):
        # At the reference, camera y points down. One controlled downward nod
        # determines camera x as well; horizontal stillness alone cannot do so.
        delta = (self.world_from_imu0.inv()*attitude(euler_deg)).as_rotvec()
        angle = np.linalg.norm(delta)
        # The requested 10–25 degree nod is sufficient, but a larger controlled
        # nod is equally useful for the rotation axis. Avoid near-vertical poses.
        if not np.deg2rad(8) <= angle <= np.deg2rad(60):
            raise ValueError('方向核对需要从基准向下俯视 8–60°，建议约 10–25°')
        down = -self.world_from_imu0.inv().apply([0., 0., 1.])
        axis = delta/angle
        if abs(axis@down) > .20:
            raise ValueError('检测到明显水平转动，请仅向下俯视，不要左右转动')
        right = -axis+down*(axis@down)
        right /= np.linalg.norm(right)
        forward = np.cross(right, down)
        forward /= np.linalg.norm(forward)
        right = np.cross(down, forward)
        self.set_mounting(np.stack([right, down, forward]))

    def relative_camera_rotation(self, euler_deg):
        if self.camera_from_imu is None:
            raise ValueError('还需核对 IMU 与相机的轴向，不能只凭一次水平姿态猜测')
        delta = (self.world_from_imu0.inv()*attitude(euler_deg)).as_matrix()
        return self.camera_from_imu@delta@self.camera_from_imu.T

    def level(self, euler_deg):
        relative = self.relative_camera_rotation(euler_deg)
        forward = relative[:, 2].copy()
        forward[1] = 0
        length = np.linalg.norm(forward)
        if length < .1:
            raise ValueError('相机接近竖直方向，当前俯视朝向不稳定')
        forward /= length
        down = np.array([0., 1., 0.])
        right = np.cross(down, forward)
        level_to_reference = np.column_stack([right, down, forward])
        corrected = level_to_reference.T@relative
        pitch_down = np.rad2deg(np.arctan2(corrected[1, 2], np.hypot(corrected[0, 2], corrected[2, 2])))
        roll_right_down = np.rad2deg(np.arctan2(corrected[1, 0], corrected[1, 1]))
        return corrected, float(pitch_down), float(roll_right_down)

    def to_dict(self):
        return {'reference_world_from_imu_xyzw': self.world_from_imu0.as_quat().tolist(),
                'samples': self.samples, 'max_angular_spread_deg': self.angular_spread_deg,
                'max_tilt_spread_deg': self.tilt_spread_deg,
                'camera_from_imu': None if self.camera_from_imu is None else self.camera_from_imu.tolist(),
                'yaw_policy': 'remove current horizontal heading before depth projection',
                'camera_axes': 'x right, y down, z forward'}
