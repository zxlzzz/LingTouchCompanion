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

#include "lingtouch/config.h"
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
// 下游：ImuAdapter 每解析出一个默认测量包（0x55 0x61，20 字节）就回调一个 ImuSample，供 GroundPose 用。
// 第一阶段 GroundPose 仍不用 IMU；这里只定接口，没有实现。
struct ImuSample {
  // App 收到这条通知的时刻，主机单调时钟（纳秒），和 DepthFrame::capture_time_ns 同一个钟。
  int64_t time_ns = 0;
  // 以下都在 IMU 自己的坐标轴下，数值按厂家协议换算好，不在这里转到相机坐标。
  // IMU 和相机在头戴件上怎么装（换到相机坐标要用）：配置 imu.axes_in_camera、imu.offset_in_camera_mm（config.h）。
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

// 要开发的就是这个：返回一个解析 BWT901BLECL5.0 BLE 默认测量包的 ImuAdapter。尚未实现。
// 用 IMU 的一方：adapter = make_wit_ble_imu_adapter(); adapter->start(回调); App 收到通知就 adapter->push_notify(...)。
std::unique_ptr<ImuAdapter> make_wit_ble_imu_adapter();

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
// HeightView：地面坐标点 → 高度图（功能四，格子定义见 types.h 的 HeightGrid）
// 用的一方：Session（session.h）在高度图模式下把它放上主阵。
// 实现的一方：写 make_height_view()，放 perception/native/（和出行图同一处）。
// 输入和出行图同一帧、同一批地面坐标点（x 右、y 前、z 上，原点在相机正下方的地面），
// 即 perception/native/src/pipeline.cpp 里交给出行图 builder_.build() 的那一批；
// 地面拟合失败的帧和出行图一样不调 build，整张为 2、status 填 kGroundFitFailed。
// 结果交给 Session::on_height_grid()，source_frame_id 填这一帧的 id。
// 参数：config.height_view.max_forward_m；地面容差沿用 config.grid.ground_tolerance_m。
// ---------------------------------------------------------------------------
class HeightView {
 public:
  virtual ~HeightView() = default;
  // 结果写进 grid->cells，grid->status 填 kOk
  virtual void build(const std::vector<GroundPoint>& points, HeightGrid* grid) = 0;
  // 当帧镜头离地高度确定射线起点，供实现验证可见空域。
  virtual void build(const std::vector<GroundPoint>& points, double /*camera_height_m*/, HeightGrid* grid) {
    build(points, grid);
  }
};

std::unique_ptr<HeightView> make_height_view(const Config& config);

// ---------------------------------------------------------------------------
// StairView：地面坐标点 → 前方楼梯（格式见 types.h 的 StairUpdate）
// 用的一方：Session——平常语音报位置、往上往下、大概几级；"对准楼梯"模式下用来引导和拼手柄画面（session.h 文件头）。
// 实现的一方：写 make_stair_view()，放 perception/native/（和出行图同一处）。
// 输入同 HeightView：同一帧、同一批地面坐标点；地面拟合失败的帧不调 build，交一个 seen = false 的结果。
// 结果交给 Session::on_stair_update()。门槛放参数表 core/config/lingtouch_defaults.conf。
// ---------------------------------------------------------------------------
class StairView {
 public:
  virtual ~StairView() = default;
  virtual void build(const std::vector<GroundPoint>& points, StairUpdate* out) = 0;
};

std::unique_ptr<StairView> make_stair_view(const Config& config);

// ---------------------------------------------------------------------------
// HazardWatch：连续的帧 → 突发风险预警（现在只有迎面过来的东西，见 types.h 的 HazardKind）
// 实现的一方：写 make_hazard_watch()，放 perception/native/。
// 每帧调一次 update()，输入同 HeightView；开始或解除时返回一个 HazardAlert，交 Session::on_hazard()；
// 没有变化返回空。地面拟合失败的帧也要调（points 传空），由实现决定怎么处理。
// ---------------------------------------------------------------------------
class HazardWatch {
 public:
  virtual ~HazardWatch() = default;
  virtual std::optional<HazardAlert> update(const std::vector<GroundPoint>& points, int64_t capture_time_ns) = 0;
};

std::unique_ptr<HazardWatch> make_hazard_watch(const Config& config);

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
