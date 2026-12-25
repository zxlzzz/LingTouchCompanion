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
#include "lingtouch/inference.h"
#include "lingtouch/result.h"
#include "lingtouch/session.h"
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
// FindView：彩色图 + 同组深度 + 地面估计 → 寻物结果（格式见 session.h 的 FindUpdate）
// 用的一方：App 外壳（鸿蒙、安卓两端都接），由 Session::on_find_target()（或 Interaction::state()）驱动：
//   - 启动准备完模型目录后调一次 load(model_dir)。
//   - 收到非空 target（进入寻物或换目标）调 start(target)；不支持的目标返回失败。
//   - 相机收到带彩色图的 FrameBundle 时，外壳用平台解码器把同帧 frame.color->jpeg 按原分辨率解成
//     RgbaImage（不要传缩小的预览图），配同时刻的 Engine::latest_grid().ground（超时或不可用传默认
//     ok = false），在后台线程串行调 process()；结果交给 Session::on_find_update()（或 Interaction::find()）。
//   - 退出寻物（收到空串）或切后台时调 stop() 清除目标并释放模型。
//   - 仍留在寻物模式但相机断连、重开流或长时间缺帧时调 reset() 清除跨帧确认状态。
// 实现的一方：写 make_find_view()，放 perception/native/。预处理（缩放补边、归一化）、模型路由与按需加载、
//   检测解码、类别阈值、跨帧确认、深度配准测距、地面水平坐标换算和近距 close_view 都在这里完成，两端共用。
//   推理只通过 backend_factory 创建的 InferenceBackend（inference.h）执行，不直接依赖 MindSpore Lite 或
//   ONNX Runtime 头文件；模型文件名、输入排布和词表放 model_dir 里，不写死单一后端格式。
// 合同与边界：
//   - 同一实例不并发；调用方在后台线程串行调用 load / start / reset / stop / process。
//   - start(target) 接收用户原词（同 UserCommand::target），内部可做别名映射；无论映射到哪个词表项，
//     返回的 FindUpdate::target 必须原样保留 start() 收到的 target，否则 Session::on_find_update() 会丢弃。
//   - FindUpdate::capture_time_ns 必须填 frame.depth.capture_time_ns（主机单调时钟，纳秒）。
//   - 未找到或候选待确认返回 kNotSeen。确认目标后，即使 !ground.ok 也保留识别结果；深度或水平参考
//     不可靠时返回 kDetected，并在可选的 diag->detail 说明原因。上述正常观测都返回 Result::success。
//   - 有可靠水平参考（如有效 ground 或经验证的水平桌面）和有效目标深度时返回 kLocated。
//     按出行图的地面坐标系算水平距离（米）和偏角（度，正前方为 0，向右为正），遵守
//     config.depth.image_mirrored；不能用相机到目标的直线距离代替水平距离。
//   - 仅当 distance_m <= config.find.within_reach_m 且能分离出可靠的目标轮廓时，改为 kReachable，
//     按 session.h 填充 close_view；不能把整个检测框或框内的桌面当成目标。
//   - 未 start、缺彩色/标定、RgbaImage 尺寸或字节数与 frame.color->resolution 不符、或后端报错时返回 Result::failure。
//   - stop() 清目标、清跨帧状态并释放常驻后端；按需加载当前目标所需模型，避免多模型同时常驻。
// ---------------------------------------------------------------------------
struct RgbaImage {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> data;  // 行优先 RGBA_8888，每像素 4 字节（R、G、B、A），共 width * height * 4 字节
};

struct FindDiagnostics {
  std::string model;       // 本帧实际跑的模型标识（如 "coco"、"world-m"），未跑模型为空
  std::string detail;      // 供调试页显示的简短状态（如候选待确认、深度不可靠、地面不可用）
  double score = 0;        // 目标类别最高候选分数（0–1），无候选为 0
  bool confirmed = false;  // 是否已通过跨帧确认
  double infer_ms = 0;     // 本帧推理后端耗时（毫秒）
  bool candidate = false;
  bool depth_valid = false;
  bool ground_valid = false;
  double center_x = 0.5;
  double center_y = 0.5;
  double box_w = 0;
  double box_h = 0;
};

using InferenceBackendFactory = std::function<std::unique_ptr<InferenceBackend>()>;

class FindView {
 public:
  virtual ~FindView() = default;
  // 校验并登记模型目录（含权重与词表/清单），不要求一次性把全部模型读入内存。
  virtual Status load(const std::string& model_dir) = 0;
  // 返回 load() 后支持查找的目标名列表（供调试页展示词表等）。
  virtual std::vector<std::string> supported_targets() const = 0;
  // 开始找 target（用户原词）；切换目标时清空上一目标的跨帧状态；未 load 或不支持的名称返回失败。
  virtual Status start(const std::string& target) = 0;
  // 清空跨帧确认状态，保留当前目标和已加载模型（相机重连、切流或跳帧后调用）。
  virtual void reset() = 0;
  // 结束寻物：清空目标与跨帧状态，并释放常驻推理后端。
  virtual void stop() = 0;
  // 处理同一采集组的深度/标定、已解码彩色图与地面估计；diag 可选。
  virtual Result<FindUpdate> process(const FrameBundle& frame, const RgbaImage& color,
                                     const GroundEstimate& ground, FindDiagnostics* diag = nullptr) = 0;
};

std::unique_ptr<FindView> make_find_view(const Config& config, InferenceBackendFactory backend_factory);

// ---------------------------------------------------------------------------
// TextReader：单张原分辨率彩色图 → 文字及其在图中的位置。无需深度、地面估计或寻物会话。
// 用的一方：外壳在后台串行调用 load(model_dir)、按需 read(color)、stop()；同一实例不并发。
// 实现的一方：在 perception/native/ 写 make_text_reader()，用 backend_factory 创建推理后端。
//   检测、裁剪、识别、词表解码和坐标还原两端共用。模型清单和配套词表从 model_dir 读取。
// ---------------------------------------------------------------------------
struct TextRegion {
  std::string text;  // 单个文字区域的 UTF-8 文本，非空
  double confidence = 0;  // 识别分数 [0, 1]，不是文字检测分数
  // 原图左上角为原点，向右、向下为正。x/y 是框左上角，横纵分别除以原图宽高。
  // 去掉模型缩放和补边后裁到图内，宽高为正，0 <= x < x+width <= 1，y 同理。
  double x = 0, y = 0, width = 0, height = 0;
};

class TextReader {
 public:
  virtual ~TextReader() = default;
  virtual Status load(const std::string& model_dir) = 0;
  // 每个文字区域单独返回，按原图中的阅读顺序排列：行从上到下，同一行从左到右。
  // 没有可信文字返回成功的空列表。
  // 未加载、图像尺寸或字节数无效、后端或解码出错时返回失败。
  virtual Result<std::vector<TextRegion>> read(const RgbaImage& color) = 0;
  // 释放模型和缓存，可重复调用；再次使用前重新 load。
  virtual void stop() = 0;
};

std::unique_ptr<TextReader> make_text_reader(InferenceBackendFactory backend_factory);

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
