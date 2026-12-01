// App 和核心之间：手柄上显示哪张图（模式）、用户指令、要说给用户听的话、手柄该显示的画面。
//
// 用的一方：App 外壳（界面、语音、手柄和相机链路），看这个文件就够。
// 实现的一方：写 make_session()，放 core/src/session.cpp。按模式拼手柄画面、什么时候说什么，都在实现里；
//             这个文件只定进出的东西。
//
// 数据怎么走：
//   相机帧 → Engine 算出出行图 → on_travel_grid()
//            （Engine 现在只有 latest_grid() 轮询，没有"算完了"的通知；把这根线接上归实现 Session 的人）
//          → HeightView 算出高度图（modules.h）→ on_height_grid()
//   寻物：Session 用 on_find_target() 告诉寻物找什么，寻物把结果交回 on_find_update()
//   手柄 SW1（FFE3 事件 0x04）、语音（Agent 解析出的指令，agent/native/include/lingtouch/agent/agent.h）→ submit()
//   Session → on_handle_frame()：App 用 Engine::encode_handle() 编成 10 字节，交手柄链路写 FFE1
//                                （手柄一次刷新约 0.6 秒，链路只发最新的一帧）
//           → on_announcement()：App 播报出来，界面上的大字只显示最近这一句
//           → on_mode_changed()：界面显示现在是哪张图
//
// 回调可能在核心的后台线程里调用，App 侧自己切回界面线程。
//
// 现行显示规则（实现照这个拼 HandleFrame；设计改了只改实现，这个文件不动）：
//   出行图：travel_frame(grid.cells)——主阵就是出行图，信号位是主阵的缩略（C4-AI 决赛版）
//   高度图：主阵就是 HeightGrid（它的 row 0 最高，放在主阵最远那一行）；信号位怎么出待定
//   找东西：within_reach 时主阵 = close_view、信号位全平（C4-AI 决赛版）；还没走近时手柄显示什么待定；
//           看到目标后，远处每 3 秒报一次方向和距离（C4-AI 决赛版）
//   预警：信号位 6 点全凸、主阵全平（11/22 定），压过上面所有画面；解除后回到当前模式的画面
//   看不见的格子（状态 2）原样交 Dot::kUnknown，凸还是平由编码时的 UnknownCellPolicy 决定
// 还没定的：几种画面用户靠什么摸出区别、切换后说不说一句、找东西时按 SW1 做什么、预警算哪些情况。
#pragma once

#include <array>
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

// 手柄上显示哪张图。只由用户切换（按 SW1 或说话），核心不自己切（11/26 定）。
enum class ViewMode : uint8_t {
  kTravel = 1,  // 出行图（俯视）：9×6，每格 40 cm，前方 1.0–3.4 m。启动时是这张
  kHeight = 2,  // 高度图（正视）：9 列 × 离地 0–2.4 m，身前约 2 m（types.h 的 HeightGrid）
  kFind = 3,    // 正在找某样东西
  kStairAlign = 4,  // 用户请求对准楼梯；检测与是否正对由感知方提供
};

// 用户发来的指令。手柄按键和语音都变成这个，交给 Session::submit()。
// 只有设计已经定了的这几种；导航、操作家电这些，设计定了再加。
struct UserCommand {
  enum class Kind : uint8_t {
    kHandleButton = 1,  // 手柄 SW1 按了一下（App 收到 FFE3 事件 0x04 就发）：出行图 ↔ 高度图来回切（10/27 定）
    kShowTravel = 2,    // 说"切到出行图"之类
    kShowHeight = 3,    // 说"看一下高度"之类
    kFind = 4,          // 说"找杯子"之类：target = 要找的东西，用用户说的原词
    kStopFind = 5,      // 不找了，回到出行图
    kAlignStairs = 6,
    kStopAlignStairs = 7,
    kDescribeAhead = 8,
    kRepeat = 9,
    kHelp = 10,
  };
  Kind kind = Kind::kHandleButton;
  std::string target;  // 只有 kFind 用
};

// 要说给用户听的一句话。
struct Announcement {
  std::string text;     // 中文，一句话
  int64_t time_ns = 0;  // 主机单调时钟
};

// 寻物交回来的结果，每处理完一帧交一次。
struct FindUpdate {
  std::string target;         // 在找的东西，和 on_find_target() 给的一样
  bool seen = false;          // 这一帧看到了没有；没看到时下面几项不用
  double bearing_deg = 0;     // 方向：0 = 正前方，向右为正（地面坐标，同出行图）
  double distance_m = 0;      // 到目标的水平距离
  bool within_reach = false;  // 进到 0.8 m 内，该在手柄上放大显示了
  // within_reach 时的放大图：只凸目标；比例和窗口位置由寻物定（C4-AI 决赛版是 5 cm 一格、窗口以目标为中心）
  std::array<Dot, kGridCells> close_view{};
  int64_t capture_time_ns = 0;
};

// 突发风险预警。谁来发、哪些情况算，等风险清单定了再说；显示已定，见文件头。
struct HazardAlert {
  bool active = false;  // true = 开始，false = 解除
  std::string kind;     // 什么风险，清单待定
};

// 消费感知方的楼梯结果，不检测楼梯、不自行判定对准。角度均相对当前朝向，右为正。
// 暂放在消费者接口中，避免替感知方定义 types.h / StairView 的生产者接口。
struct SessionStairUpdate {
  uint64_t source_frame_id = 0;
  int64_t capture_time_ns = 0;
  bool seen = false;
  std::optional<bool> ascending;
  std::optional<int> steps;
  std::optional<double> bearing_deg;
  std::optional<double> distance_m;
  std::optional<double> turn_right_deg;
  bool aligned = false;
  std::optional<double> extension_heading_deg;
};

// 只接实测物体；类别只有提供者确实给出时才填写。必须和出行图同帧才用于描述。
struct SceneObservation {
  std::string label;
  double bearing_deg = 0;
  double distance_m = 0;
};
struct SessionSceneUpdate {
  uint64_t source_frame_id = 0;
  int64_t capture_time_ns = 0;
  std::vector<SceneObservation> observations;
};

struct SessionOptions {
  // 单调时钟可注入，主机测试不用真实等待。年龄限制仅隔离旧结果，不改变感知阈值。
  std::function<int64_t()> now_ns;
  int64_t max_data_age_ns = 3000000000LL;
  bool announce_mode_changes = false;  // 切换播报尚未定，默认不擅自添加
  // 高度图信号位尚未定：生产端不填时不发布不完整画面；测试可显式给定策略核对主阵。
  std::optional<std::array<Dot, kSignalDots>> height_signal;
};

struct SessionCallbacks {
  std::function<void(const HandleFrame&)> on_handle_frame;    // 手柄该换成这一帧
  std::function<void(const Announcement&)> on_announcement;   // 说这句话
  std::function<void(ViewMode)> on_mode_changed;              // 现在换成了这张图
  std::function<void(const std::string& target)> on_find_target;  // 开始找 target；空串 = 停
  std::function<void(const std::string& reason)> on_handle_unavailable;
  std::function<void(bool)> on_stair_alignment;  // 感知方按需接入；不提供检测实现
};

class Session {
 public:
  virtual ~Session() = default;

  // 开始：随后用 on_mode_changed 报一次当前模式（出行图）
  virtual Status start(SessionCallbacks callbacks) = 0;
  // 停：返回后不再调任何回调；手柄停在最后一帧
  virtual void stop() = 0;
  virtual ViewMode mode() const = 0;

  // ---- 用户
  virtual void submit(const UserCommand& command) = 0;
  // 别的模块要说的话（比如 Agent 的回答）也从这里走，界面和播报只听 on_announcement 一处
  virtual void say(const std::string& text) = 0;

  // ---- 内容：各模块每出一个新结果就交一次，用不用由 Session 按当前模式定
  virtual void on_travel_grid(const OccupancyGrid& grid) = 0;
  virtual void on_height_grid(const HeightGrid& grid) = 0;
  virtual void on_find_update(const FindUpdate& update) = 0;
  virtual void on_hazard(const HazardAlert& alert) = 0;
  virtual void on_stairs(const SessionStairUpdate& update) = 0;
  virtual void on_scene(const SessionSceneUpdate& update) = 0;
  // 相机停止/新会话/断开时调用，清除旧结果；不修改当前用户模式。
  virtual void invalidate_perception() = 0;
  // 平台定时调用：即使相机静默，旧画面也会失效。
  virtual void tick() = 0;
};

// 实现的一方要写的
std::unique_ptr<Session> make_session(const Config& config);
std::unique_ptr<Session> make_session(const Config& config, SessionOptions options);

}  // namespace lingtouch
