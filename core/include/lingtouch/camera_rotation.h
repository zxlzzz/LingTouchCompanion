#pragma once
#include "lingtouch/modules.h"

namespace lingtouch {
struct CameraRotationConfig {
  // p_camera = C * p_imu，行优先、右手正交旋转矩阵（det=+1）。
  // 没有通用安装方向；调用方必须实测后显式 configure，不自动启用单位阵。
  std::array<double, 9> camera_from_imu{{1,0,0, 0,1,0, 0,0,1}};
  int64_t max_nearest_ns = 50000000;  // 单边最近样本允许时间差
  int64_t max_bracket_ns = 130000000; // 插值两端允许跨度
  size_t capacity = 512;
  int64_t max_frame_age_ns = 500000000; // 手机诊断中允许的最旧帧年龄
};

enum class CameraRotationCode {
  kOk, kNotConfigured, kNoImu, kNoReference, kInvalidTime, kTimeMismatch
};

struct CameraRotationEstimate {
  CameraRotationCode code = CameraRotationCode::kNotConfigured;
  uint64_t frame_id = 0;
  int64_t capture_time_ns = 0;
  int64_t reference_time_ns = 0;
  int64_t imu_before_ns = 0, imu_after_ns = 0;
  int64_t nearest_delta_ns = 0; // 最近样本时刻减去帧时刻；正数代表晚于帧
  bool interpolated = false;
  bool euler_valid = false; // 俯仰接近 ±90° 时欧拉角奇异，仅使用矩阵
  // p_reference_camera = R * p_current_camera；失败时不可使用此矩阵。
  std::array<double, 9> reference_from_camera{{1,0,0, 0,1,0, 0,0,1}};
  // R = Ry(yaw_right) * Rx(-pitch_down) * Rz(roll_clockwise)，单位度。
  double yaw_right_deg = 0, pitch_down_deg = 0, roll_clockwise_deg = 0;
};

class CameraRotationEstimator {
 public:
  virtual ~CameraRotationEstimator() = default;
  // 方法线程安全。成功配置/重置清除参考姿态及缓存；失败配置保留原配置。
  virtual Status configure(const CameraRotationConfig& config) = 0;
  virtual void reset() = 0; // 保留已验证的安装配置
  // 支持厂家融合欧拉角 R_WI=Rz(yaw)Ry(pitch)Rx(roll)，或 wxyz 四元数。
  // BWT901BLECL5.0 融合欧拉角约定已真机方向验证并与独立标定数据核对；不对加速度二次积分，不积分陀螺漂移。
  // 乱序、非正时间、非法姿态拒绝；同时间戳取最后一个完整测量包。
  virtual Status push(const ImuSample& sample) = 0;
  virtual Status set_reference(int64_t host_time_ns) = 0;
  virtual CameraRotationEstimate estimate(uint64_t frame_id, int64_t capture_time_ns) const = 0;
};

std::unique_ptr<CameraRotationEstimator> make_camera_rotation_estimator();
const char* camera_rotation_code_name(CameraRotationCode code);
// 失败时 rotation/angles 为 null；日志能区分未知与真正的零旋转。
std::string camera_rotation_json(const CameraRotationEstimate& estimate);

} // namespace lingtouch
