// 各模块接口，按《视觉方案 v1.0》第 9 节的模块划分命名。
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "lingtouch/result.h"
#include "lingtouch/tactile.h"
#include "lingtouch/types.h"

namespace lingtouch {

// 相机坐标系下的点：x 右、y 下、z 前（米）。
struct Point3 {
  double x = 0, y = 0, z = 0;
};

// 地面坐标系下的点：x 右、y 前（相机前方在地面的投影）、z 上；原点为相机在地面的垂直投影。
struct GroundPoint {
  double x = 0, y = 0, z = 0;
};

// ---------------------------------------------------------------------------
// SensorAdapter：CS30 设备发现、开关流、取帧和读取当前流的标定。
// ---------------------------------------------------------------------------
enum class CameraStreamMode { kDepth, kDepthRgb };

struct CameraResolution {
  int width = 0;
  int height = 0;
};

struct CameraStreamProfile {
  CameraStreamMode mode = CameraStreamMode::kDepth;
  CameraResolution depth;
  std::optional<CameraResolution> color;  // 仅 kDepthRgb 有彩色分辨率。
};

struct CameraColorCalibration {
  CameraIntrinsics intrinsics;  // 对应当前输出的彩色分辨率。
  // 两相机坐标均为 x 右、y 下、z 前。p_rgb = R * p_depth + t，点和 t 均为毫米，R 按行存储。
  std::array<double, 9> rgb_from_depth_rotation{};
  std::array<double, 3> rgb_from_depth_translation_mm{};
};

struct CameraCalibration {
  CameraIntrinsics depth;  // 对应当前输出的深度分辨率。
  DepthMeaning depth_meaning = DepthMeaning::kOpticalAxisZ;
  std::optional<CameraColorCalibration> color;  // 仅 kDepthRgb 有完整彩色标定。
};

struct CameraColorFrame {
  CameraResolution resolution;
  std::vector<uint8_t> jpeg;
};

struct FrameBundle {
  // 深度为行优先 uint16 毫米，0 表示无效。capture_time_ns 是拼帧完成时的
  // 主机单调时钟（与 ImuSample::time_ns 同源），不是硬件曝光时刻。
  DepthFrame depth;
  // 与深度同一采集组，共用 depth.frame_id。两路仍在各自的像素坐标系中。
  std::optional<CameraColorFrame> color;
  std::shared_ptr<const CameraCalibration> calibration;  // 成功取帧时必有值，可随帧保留。
};

struct CameraCaptureSettings {
  // 设备报告的配置帧率；实收帧率由调用方按时间戳统计。
  std::optional<double> configured_fps;
  std::optional<int> depth_integration_us;
  // 当前深度分辨率允许的积分时间范围，含上下限。查询不到的字段留空。
  std::optional<std::array<int, 2>> depth_integration_range_us;
};

enum class CameraCode {
  kOk,
  kDeviceNotFound,
  kPermissionDenied,
  kOpenFailed,
  kUnsupportedProfile,
  kStartFailed,
  kCalibrationUnavailable,
  kNoNewFrame,
  kDisconnected,
  kStreamInterrupted,
  kInvalidState,
  kIoError,
};

struct CameraStatus {
  CameraCode code = CameraCode::kOk;
  std::string message;  // 出错时可带底层错误信息，调用方按 code 判断。

  explicit operator bool() const { return code == CameraCode::kOk; }
};

class SensorAdapter {
 public:
  virtual ~SensorAdapter() = default;
  // 可选。打开设备后通过 kDisconnected 或 kStreamInterrupted 通知异常。
  // 回调可能在后台线程执行，调用方应转发事件后再操作设备。
  using EventCallback = std::function<void(const CameraStatus&)>;

  // 调用方串行调用下列方法，并在平台侧取得 USB 权限。出参仅在成功时更新。
  // 枚举成功但没有设备时返回空列表。ID 从本次枚举取得，重新插入后应重新枚举。
  virtual CameraStatus find_devices(std::vector<std::string>& device_ids) = 0;
  virtual CameraStatus open_device(const std::string& device_id, EventCallback on_event = {}) = 0;

  // 打开后查询实际支持的流配置组合。开流时传入其中一项。
  virtual CameraStatus get_stream_profiles(std::vector<CameraStreamProfile>& profiles) = 0;
  // 成功表示已发起取流。帧和标定可能稍后才可用。
  virtual CameraStatus start_streaming(const CameraStreamProfile& profile) = 0;
  // 查询当前流。标定未就绪或缺少当前模式需要的字段时返回 kCalibrationUnavailable。
  virtual CameraStatus get_calibration(std::shared_ptr<const CameraCalibration>& calibration) = 0;
  virtual CameraStatus get_capture_settings(CameraCaptureSettings& settings) = 0;

  // 取比 after_frame_id 新的最新一组数据，首次传 0。帧号从 1 起，同一对象内递增。
  // 暂时没有新帧时返回 kNoNewFrame。有帧但标定不全时返回 kCalibrationUnavailable。
  // 停流、重新开流和断开后均不得返回上一次会话的缓存帧。
  virtual CameraStatus get_latest_frame(uint64_t after_frame_id, FrameBundle& frame) = 0;

  // 停流后设备仍然打开，可以重新开流。关闭会停止取流并释放设备，返回后没有回调。
  virtual CameraStatus stop_streaming() = 0;
  virtual CameraStatus close_device() = 0;
};

// ---------------------------------------------------------------------------
// Registration：RGB、深度、外参 → 可关联的像素/点及可见性（仅接口）
// ---------------------------------------------------------------------------
struct RegisteredPixel {
  int depth_u = 0, depth_v = 0;
  double rgb_u = 0, rgb_v = 0;
  bool visible_in_rgb = false;
};

class Registration {
 public:
  virtual ~Registration() = default;
  virtual Result<std::vector<RegisteredPixel>> register_depth_to_rgb(const FrameBundle& frame) = 0;
};

// ---------------------------------------------------------------------------
// GroundPose：深度点、安装参数、可选 IMU → 地面/局部变换/质量
// ---------------------------------------------------------------------------
// IMU 用的是 WitMotion BWT901BLECL5.0，BLE 直连手机。
// 上游：App 收到 BLE 通知（特征 0000ffe4-...）后不解析，原样把字节和收到时刻推给 ImuAdapter；
//       解析放在 C++ 核心里，鸿蒙和安卓共用一份。
// 下游：每解析出一个默认测量包（0x55 0x61，20 字节）就回调一个 ImuSample。
// 出行可把样本送入 CameraRotationEstimator，按对应的深度帧时间获取旋转。
struct ImuSample {
  // App 收到这条通知的时刻，主机单调时钟（纳秒），和 DepthFrame::capture_time_ns 同一个钟。
  int64_t time_ns = 0;
  // 以下都在 IMU 自己的坐标轴下，数值按厂家协议换算好，不在这里转到相机坐标。
  std::array<double, 3> accel_g{{0, 0, 0}};      // Ax Ay Az，单位 g
  std::array<double, 3> gyro_dps{{0, 0, 0}};     // Wx Wy Wz，单位 °/s
  std::array<double, 3> euler_deg{{0, 0, 0}};    // Roll Pitch Yaw，单位 °，模块自己融合解算出的姿态
  // 四元数不在默认包里，要另发读寄存器指令才有；没读到时 has_quat = false。
  bool has_quat = false;
  std::array<double, 4> quat{{1, 0, 0, 0}};      // Q0 Q1 Q2 Q3
};

class ImuAdapter {
 public:
  virtual ~ImuAdapter() = default;
  using SampleCallback = std::function<void(const ImuSample&)>;
  virtual Status start(SampleCallback on_sample) = 0;
  virtual void stop() = 0;
  // App 每收到一次 BLE 通知调用一次；data 是通知原始字节，一次可能不止一个包，也可能被拆开。
  virtual void push_notify(const uint8_t* data, size_t size, int64_t host_time_ns) = 0;
};

// 返回一个解析 BWT901BLECL5.0 BLE 默认测量包的 ImuAdapter。
// 用 IMU 的一方：adapter = make_wit_ble_imu_adapter(); adapter->start(回调); App 收到通知就 adapter->push_notify(...)。
std::unique_ptr<ImuAdapter> make_wit_ble_imu_adapter();

// 出行用的相机姿态变化估计。调用方串行调用这些方法。
// 两路时间戳必须来自同一主机单调时钟，单位纳秒。
class CameraRotationEstimator {
 public:
  virtual ~CameraRotationEstimator() = default;

  // 不用 CS30 帧。开始新会话，清空旧样本和基准。任一路设备重连后重新调用。
  // camera_from_imu 是将 IMU 坐标转到 CS30 坐标的固定安装旋转矩阵，按行存储。
  // max_sample_delta_ns 是帧与用于估计的 IMU 样本之间允许的最大时间差，必须大于 0。
  virtual Status reset(const std::array<double, 9>& camera_from_imu,
                       int64_t max_sample_delta_ns) = 0;

  // 不用 CS30 帧。接收现有 ImuAdapter 输出的样本。
  virtual void push_sample(const ImuSample& sample) = 0;

  // 用 CS30 参考深度帧的 capture_time_ns。没有时间差在限值内的样本则返回失败。
  virtual Status set_reference(int64_t cs30_frame_time_ns) = 0;

  // 用当前 CS30 深度帧的 capture_time_ns。无基准或样本超出时间差限值则返回失败。
  // 返回行优先旋转矩阵，把当前相机坐标下的方向转到参考帧坐标。
  virtual Result<std::array<double, 9>> rotation_at(int64_t cs30_frame_time_ns) const = 0;
};

class GroundPose {
 public:
  virtual ~GroundPose() = default;
  virtual GroundEstimate estimate(const std::vector<Point3>& camera_points, const ImuSample* imu) = 0;
};

// ---------------------------------------------------------------------------
// GeometryGrid：地面坐标点、可见性 → grid、ground_seen、free_coverage
// ---------------------------------------------------------------------------
class GeometryGrid {
 public:
  virtual ~GeometryGrid() = default;
  // points 已转到地面坐标系；结果写进 grid->cells / grid->diag
  virtual void build(const std::vector<GroundPoint>& points, OccupancyGrid* grid) = 0;
};

// ---------------------------------------------------------------------------
// TravelProcessor：出行的公共入口。调用方按顺序提交深度帧，取回 9×6 栅格。
// ---------------------------------------------------------------------------
class TravelProcessor {
 public:
  virtual ~TravelProcessor() = default;

  // 只用 frame.depth 和深度标定。reference_from_camera 是当前帧对应的
  // CameraRotationEstimator::rotation_at() 结果。无可用姿态时传 nullptr，仍按深度处理。
  // 旋转基准是参考相机帧。输出栅格仍遵循 OccupancyGrid 的地面坐标、行列和未知格定义。
  // 输出带当前帧的帧号和时间戳，处理失败由 GridStatus 表示。
  virtual OccupancyGrid process(const FrameBundle& frame,
                                const std::array<double, 9>* reference_from_camera = nullptr) = 0;

  // 离开出行、相机重开或 IMU 姿态基准改变时，清除历史帧和处理状态。
  virtual void reset() = 0;
};

// ---------------------------------------------------------------------------
// FindSession：寻物的公共入口。上层给目标名和配对帧，取得定位和近距点阵。
// ---------------------------------------------------------------------------
enum class FindState { kSearching, kDepthUnavailable, kLocated };

struct FindPosition {
  double distance_m = 0;   // 目标的水平距离，单位米。
  double bearing_deg = 0;  // 正前方为 0，向右为正，单位度。
};

struct FindFootprint {
  double cell_size_m = 0;
  // 9 列 × 6 行，行优先。第 0 行最远，第 0 列在左。0 平、1 凸。
  std::array<uint8_t, kGridCells> cells{};
};

struct FindObservation {
  uint64_t source_frame_id = 0;
  FindState state = FindState::kSearching;
  std::optional<FindPosition> position;     // kLocated 时有有效位置。
  bool near = false;  // 已定位且到近距。为 true 时点阵仍可能在成形。
  std::optional<FindFootprint> footprint;  // 已定位、进入近距且形状就绪时有值。
};

class FindSession {
 public:
  virtual ~FindSession() = default;

  // 目标支持瓶子、杯子、香蕉、苹果、橙子、手机、鼠标、椅子及现有别名。
  // 未识别的名称返回失败，维持当前会话。开始或换目标成功时清除上一目标状态。
  virtual Status start(const std::string& target_name) = 0;

  // 调用方按顺序传入第 1 项驱动的彩色＋深度配对帧及标定。
  // 没找到返回 kSearching。认出但无法可靠测距时返回 kDepthUnavailable。
  // 未开始寻物或输入缺少配对帧、标定时，返回 Result 失败。
  virtual Result<FindObservation> process(const FrameBundle& frame) = 0;

  // 结束寻物并清空跟踪记录。相机断开时调用，重连后可重新开始。
  virtual void stop() = 0;
};

// ---------------------------------------------------------------------------
// RGBInstance：RGB → 掩膜、类别分数；配准深度 → 观测点集合（仅接口）
// ---------------------------------------------------------------------------
struct InstanceMask {
  std::string label;
  double class_score = 0;  // 只是类别分数，不是校准过的可信度
  int width = 0, height = 0;
  std::vector<uint8_t> mask;
};

class RGBInstance {
 public:
  virtual ~RGBInstance() = default;
  virtual Result<std::vector<InstanceMask>> segment(const std::vector<uint8_t>& rgb, int width, int height) = 0;
};

// ---------------------------------------------------------------------------
// SpatialLMService：对齐点云、来源快照 → 原始布局和结构候选（仅接口）
// 点云编码器以后要把稀疏卷积改写成"预算邻居表 + 取特征 + 矩阵乘"，本次不做。
// ---------------------------------------------------------------------------
struct LayoutCandidate {
  std::string kind;   // wall / door / window / object
  std::string label;  // 物体类别
  std::array<double, 3> center{{0, 0, 0}};
  std::array<double, 3> size{{0, 0, 0}};
  double yaw = 0;
};

struct SpatialLMRequest {
  uint64_t frame_id = 0;
  int64_t capture_time_ns = 0;
  std::string calibration_id;
  std::vector<Point3> points;  // 已对齐到模型坐标 M
};

class SpatialLMService {
 public:
  virtual ~SpatialLMService() = default;
  virtual Result<std::vector<LayoutCandidate>> analyze(const SpatialLMRequest& request) = 0;
};

// ---------------------------------------------------------------------------
// EvidenceFusion：观测、候选、坐标与时间状态 → 语义信息/独立预测层（仅接口）
// 规则：模型输出只给已经测出来的点团贴类别，不生成、不清除实测格子。
// ---------------------------------------------------------------------------
struct SemanticLayer {
  uint64_t source_frame_id = 0;
  std::vector<LayoutCandidate> supported;  // 有实测点支撑
  std::vector<LayoutCandidate> predicted;  // 无点支撑，只进预测层
};

class EvidenceFusion {
 public:
  virtual ~EvidenceFusion() = default;
  virtual SemanticLayer fuse(const OccupancyGrid& measured, const std::vector<InstanceMask>& masks,
                             const std::vector<LayoutCandidate>& layout) = 0;
};

// ---------------------------------------------------------------------------
// OutputAdapter：实测 grid、质量状态 → GUI、JSON、触觉协议
// ---------------------------------------------------------------------------
class TactileEncoder {
 public:
  virtual ~TactileEncoder() = default;
  // 状态 2 的表示方式必须由调用方显式给出。
  virtual Result<std::vector<uint8_t>> encode(const OccupancyGrid& grid, UnknownCellPolicy policy) const = 0;
};

// 旧板（V2.8 固件，15 字节）编码器。
class LegacyBoardEncoder final : public TactileEncoder {
 public:
  explicit LegacyBoardEncoder(LegacyBoardLayout layout) : layout_(layout) {}
  Result<std::vector<uint8_t>> encode(const OccupancyGrid& grid, UnknownCellPolicy policy) const override {
    Result<LegacyFrame> f = encode_legacy_frame(grid.cells, policy, layout_);
    if (!f) return Result<std::vector<uint8_t>>::failure(f.error());
    return Result<std::vector<uint8_t>>::success(std::vector<uint8_t>(f.value().begin(), f.value().end()));
  }

 private:
  LegacyBoardLayout layout_;
};

class OutputAdapter {
 public:
  virtual ~OutputAdapter() = default;
  virtual void publish(const OccupancyGrid& grid) = 0;
};

}  // namespace lingtouch
