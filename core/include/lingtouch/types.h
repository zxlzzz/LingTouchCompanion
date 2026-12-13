// 端侧核心共用的数据类型。不依赖任何平台接口。
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace lingtouch {

// ---------------------------------------------------------------------------
// 深度帧
// ---------------------------------------------------------------------------

// 深度值的含义。CS30 是光轴 Z 还是沿视线的径向距离，目前未确认，
// 做成可切换（配置 depth.meaning），真机用平面检查判断。
enum class DepthMeaning : uint8_t { kOpticalAxisZ = 1, kRadialDistance = 2 };

// 相机内参与畸变（OpenCV 径向-切向模型 k1 k2 p1 p2 k3）。
struct CameraIntrinsics {
  int width = 0;
  int height = 0;
  double fx = 0, fy = 0, cx = 0, cy = 0;
  double k1 = 0, k2 = 0, p1 = 0, p2 = 0, k3 = 0;
  // 内参来源与版本，例如 "cs30:HV0130315L0294:blob-sha256-…"；随每一帧结果一起输出。
  std::string id;
  // true = 字段含义是推断出来的（标定 blob 无 schema 解码），不是厂家文档确认的。
  bool inferred = true;
};

struct DepthFrame {
  uint64_t frame_id = 0;
  // 帧拼完时刻，主机单调时钟（纳秒）。
  int64_t capture_time_ns = 0;
  int width = 0;
  int height = 0;
  std::vector<uint16_t> depth_mm;  // 行优先，单位毫米
  std::string intrinsics_id;       // 解析这帧时使用的内参版本
};

// ---------------------------------------------------------------------------
// 9×6 栅格（Hsinlung 定的范围：左右 ±1.8 m，前方 1.0–3.4 m，每格 40 cm）
// ---------------------------------------------------------------------------

constexpr int kGridCols = 9;
constexpr int kGridRows = 6;
constexpr int kGridCells = kGridCols * kGridRows;
constexpr double kCellSizeM = 0.4;
constexpr double kGridXMinM = -1.8;  // 第 0 列左边界（x 向右）
constexpr double kGridYMinM = 1.0;   // 最近一行的近边界（y 向前）
// 判 0 时把每格切成 4×4 个 10 cm 小块
constexpr int kSubblocksPerSide = 4;
constexpr int kSubblocksPerCell = kSubblocksPerSide * kSubblocksPerSide;
constexpr double kSubblockSizeM = kCellSizeM / kSubblocksPerSide;

// 0 = 格内 4×4 小块都看到地面且高度带内无点；1 = 高度带内实测点达到门槛（优先于 0），
//     地面往下落的格子（坑、下行台阶、站台边）也算 1（11/29 定：坑算障碍）；
// 2 = 其余一律（看不到、被挡、视野外、无效）。
enum class CellState : uint8_t { kFree = 0, kOccupied = 1, kUnknown = 2 };

// 行号约定与 experiments/chi2027/visionss/frame_converter.py 一致：row 0 最远（3.0–3.4 m），
// row 5 最近（1.0–1.4 m）；col 0 最左（x ∈ [-1.8, -1.4)），以相机朝向为准、未做穿戴镜像。
inline int cell_index(int row, int col) { return row * kGridCols + col; }

struct CellDiagnostics {
  uint32_t band_points = 0;         // 高度带内的实测点
  uint32_t ground_points = 0;       // 地面容差内的点
  uint32_t other_points = 0;        // 低于高度带下限或高于上限、又不算地面的点
  uint8_t ground_subblocks_seen = 0;  // 0–16，有足够地面点的 10 cm 小块数
};

enum class GridStatus : uint8_t {
  kOk = 0,
  kNoFrame = 1,        // 还没有收到帧
  kNoCalibration = 2,  // 没有可用内参
  kPoseUnavailable = 4,  // IMU 检障已启用，但本帧没有可用的水平参考或姿态
  kGroundFitFailed = 3,  // 地面拟合失败：降级，整张图为 2
};

const char* grid_status_name(GridStatus s);

struct GroundEstimate {
  bool ok = false;
  std::string failure;  // 失败原因（ok 时为空）
  // 相机坐标系（x 右、y 下、z 前）里的地面法线（指向相机一侧，即"上"）和相机离地高度：
  // 点 P 的离地高度 = normal·P + height_m
  std::array<double, 3> normal{{0, 0, 0}};
  double height_m = 0;
  double pitch_deg = 0;  // 仅供显示：光轴相对水平面向下为正
  double roll_deg = 0;   // 仅供显示
  double rms_m = 0;      // 内点到平面的均方根距离
  uint32_t candidates = 0;
  uint32_t inliers = 0;
};

// 各阶段剩下的像素数，便于在界面和报告里看清楚数据丢在哪一步。
struct PipelineCounts {
  uint32_t pixels = 0;
  uint32_t value_valid = 0;    // 去掉 0、恰为 1、小于下限、大于上限、超出畸变模型可逆范围之后
  uint32_t after_wrap = 0;     // 去掉疑似相位绕回的孤立近点之后
  uint32_t after_flying = 0;   // 去掉边缘飞点之后
  uint32_t in_grid = 0;        // 落进 9×6 范围的点
};

struct OccupancyGrid {
  uint64_t source_frame_id = 0;
  int64_t capture_time_ns = 0;
  std::string intrinsics_id;
  GridStatus status = GridStatus::kNoFrame;
  std::array<CellState, kGridCells> cells{};
  std::array<CellDiagnostics, kGridCells> diag{};
  GroundEstimate ground;
  PipelineCounts counts;
  bool imu_depth = false;  // 使用实测镜头高度与 IMU，不做地面拟合

  OccupancyGrid() { cells.fill(CellState::kUnknown); }
};

// ---------------------------------------------------------------------------
// 高度图（功能四，10/27 定）：身前一段的正视图
// ---------------------------------------------------------------------------
// 列和出行图一样：9 列，每列 40 cm，左右 ±1.8 m，col 0 最左。
// 行换成离地高度，每行 40 cm：row 0 最高（2.0–2.4 m），row 5 最低（0–0.4 m）。
// 只投脚下到身前 height_view.max_forward_m（默认 2 m）这一段，出行图不管的脚下那 1 m 也算进来。
// cells：0 = 本帧已观测投影部分空闲且没有障碍回波；1 = 障碍回波达到点数门槛；
// 2 = 覆盖不足、被挡、视野外、没数据或仅有零星障碍回波。
// 0 的覆盖证据可来自不同深度，未观测深度区间仍不确定。
// 地面本身不算东西（和出行图一样按 grid.ground_tolerance_m 去掉地面点）；底行不表示地面
// （几种画面靠切换时那句语音区分，手柄上不另做标记，11/29 定）。
constexpr double kHeightRowM = 0.4;
constexpr double kHeightTopM = 2.4;  // = kHeightRowM × kGridRows

struct HeightGrid {
  uint64_t source_frame_id = 0;  // 和同一帧的出行图相同
  int64_t capture_time_ns = 0;
  GridStatus status = GridStatus::kNoFrame;  // 地面拟合失败时整张为 2，同出行图
  std::array<CellState, kGridCells> cells{};

  HeightGrid() { cells.fill(CellState::kUnknown); }
};

// ---------------------------------------------------------------------------
// 楼梯（11/29 定）：StairView（modules.h）每帧交一个，给 Session::on_stair_update()
// ---------------------------------------------------------------------------
// 方向都是度，0 = 正前方，向右为正；和出行图一样按相机朝向算（头偏移做好后由 Session 换算成按身体朝向）。
struct StairUpdate {
  uint64_t source_frame_id = 0;  // 和同一帧的出行图相同
  int64_t capture_time_ns = 0;
  bool seen = false;          // 这一帧看到楼梯没有；没看到时下面几项不用
  bool going_up = true;       // true = 从这里往上走，false = 往下走
  int step_count = 0;         // 看得到的大约几级；数不出来填 0
  double bearing_deg = 0;     // 最近一级的中点在哪个方向
  double distance_m = 0;      // 到最近一级边沿的水平距离
  double face_deg = 0;        // 要正对最近一级还得转多少：0 = 已正对，正数 = 往右转
  double run_deg = 0;         // 楼梯往前延伸的方向（按看得到的后几级算）；楼梯中途拐弯时跟着变
};

// ---------------------------------------------------------------------------
// 突发风险预警（HazardWatch → Session::on_hazard()）。显示见 session.h 文件头
// ---------------------------------------------------------------------------
enum class HazardKind : uint8_t {
  kOncoming = 1,  // 迎面过来、几秒内会碰上的东西；人自己走向静止的东西不算（11/29 定：现在只算这一种）
};

struct HazardAlert {
  bool active = false;  // true = 开始，false = 解除
  HazardKind kind = HazardKind::kOncoming;
  double bearing_deg = 0;  // 从哪个方向来，同 StairUpdate
  int64_t capture_time_ns = 0;
};

}  // namespace lingtouch
