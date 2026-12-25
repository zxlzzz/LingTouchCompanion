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
//          → StairView 看楼梯（modules.h）→ on_stair_update()
//          → HazardWatch 看迎面过来的东西（modules.h）→ on_hazard()
//   寻物：Session 用 on_find_target() 告诉寻物找什么，寻物把结果交回 on_find_update()
//   手柄 SW1（FFE3 事件 0x04）、语音（Agent 解析出的指令，agent/native/include/lingtouch/agent/agent.h）→ submit()
//   Session → on_handle_frame()：App 用 Engine::encode_handle() 编成 10 字节，交手柄链路写 FFE1
//                                （手柄一次刷新约 0.6 秒，链路只发最新的一帧）
//           → on_announcement()：App 播报出来，界面上的大字只显示最近这一句
//           → on_mode_changed()：界面显示现在是哪张图
//           → on_help_request()：用户说了"求助"，怎么求助由 App 定
//
// 回调可能在核心的后台线程里调用，App 侧自己切回界面线程。
//
// 现行显示规则（实现照这个拼 HandleFrame 和说的话；设计改了只改实现和这一段）：
//   换模式：每次换都说一句现在是哪张图；几种画面靠这句区分，手柄上不另做标记
//   出行图：travel_frame(grid.cells)——主阵就是出行图，信号位是主阵的缩略（C4-AI 决赛版）
//   高度图：主阵就是 HeightGrid（它的 row 0 最高，放在主阵最远那一行）；信号位全平
//   找东西：只识别到目标时提示暂时无法确定距离；已定位后每 3 秒报一次方向和距离。
//           进入 kReachable 时提示已靠近，主阵显示 close_view；其余状态主阵全平。信号位全平。
//   楼梯（平常）：出行图、高度图下看到楼梯时说一句大概位置、往上还是往下、大概几级，只报不引导；
//           同一段楼梯不反复报（怎么算同一段由实现定）
//   对准楼梯：用户觉得自己对不准时说"帮我对准楼梯"进来。先用语音引导转到正对最近一级（face_deg 回到 0 附近），
//           这时手柄全平；正对以后主阵凸一条从近往远的线，方向 = run_deg：线竖直 = 方向对了，往哪边歪就往哪边转，
//           楼梯中途拐弯时线跟着歪；信号位全平。触点只表示方向，不画楼梯的形状
//   手柄 SW1：出行图 ↔ 高度图来回切；找东西、对准楼梯时按一下 = 退出，回到出行图
//   预警：信号位 6 点全凸、主阵全平（11/22 定），压过上面所有画面；解除后回到当前模式的画面。现在只算迎面过来的东西
//   看不见的格子（状态 2）原样交 Dot::kUnknown，编码时按配置 tactile.unknown_cell_policy 当平（11/29 定）
//   语音指令："前面有什么" = 用最近的出行图和楼梯结果说一句；"再说一遍" = 重说上一句；"求助" = 调 on_help_request
//   方向：播报和楼梯的线都按相机朝向（同出行图）；头偏移（IMU 那块）做好后改按身体朝向，转头时不跟着变
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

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
  kStairs = 4,  // 对准楼梯（11/29 定）
};

// 用户发来的指令。手柄按键和语音都变成这个，交给 Session::submit()。
// 只有设计已经定了的这几种；导航、操作家电、偏移引导这些，设计定了再加。
struct UserCommand {
  enum class Kind : uint8_t {
    kHandleButton = 1,  // 手柄 SW1 按了一下（App 收到 FFE3 事件 0x04 就发）：出行图 ↔ 高度图来回切（10/27 定）；
                        // 找东西、对准楼梯时 = 退出回出行图
    kShowTravel = 2,    // 说"切到出行图"之类
    kShowHeight = 3,    // 说"看一下高度"之类
    kFind = 4,          // 说"找杯子"之类：target = 要找的东西，用用户说的原词
    kStopFind = 5,      // 不找了，回到出行图
    kAlignStairs = 6,   // "帮我对准楼梯"
    kStopAlign = 7,     // 不用对准了，回到出行图
    kWhatsAhead = 8,    // "前面有什么"
    kRepeat = 9,        // "再说一遍"：重说上一句
    kHelp = 10,         // "求助"：Session 调 on_help_request
  };
  Kind kind = Kind::kHandleButton;
  std::string target;  // 只有 kFind 用
};

// 要说给用户听的一句话。
struct Announcement {
  std::string text;     // 中文，一句话
  int64_t time_ns = 0;  // 主机单调时钟
};

// 寻物每帧只交一个状态，可以直接进入任一状态。丢失目标或定位失效时不沿用上一帧的距离和触点。
enum class FindState : uint8_t {
  kNotSeen,    // 未看到或候选尚未确认
  kDetected,   // 已确认目标，但无法可靠定位
  kLocated,    // 水平定位可靠，尚未走近或近距轮廓不可靠
  kReachable,  // 水平距离不超过 find.within_reach_m 且 close_view 可用
};

struct FindUpdate {
  std::string target;         // 在找的东西，和 on_find_target() 给的一样
  FindState state = FindState::kNotSeen;
  // 仅 kLocated / kReachable 填写方向和距离。
  double bearing_deg = 0;     // 方向：0 = 正前方，向右为正（地面坐标，同出行图）
  double distance_m = 0;      // 到目标的水平距离
  // 仅 kReachable 填写 9×6 近距放大图，窗口以目标为中心，只凸目标，比例由寻物定。
  std::array<Dot, kGridCells> close_view{};
  int64_t capture_time_ns = 0;  // 所有状态都填 frame.depth.capture_time_ns（主机单调时钟，纳秒）
};

// 构造时的可选项；不填用默认值。
struct SessionOptions {
  std::function<int64_t()> now_ns;           // 时钟，默认主机单调时钟（测试时换成假时钟）
  int64_t max_data_age_ns = 3000000000LL;    // 各模块结果超过这么久没更新就当没有
  bool announce_mode_changes = true;         // 换模式时说一句现在是哪张图
  double stair_face_tolerance_deg = 0;       // 对准楼梯：|face_deg| 不超过它就算正对
};

struct SessionCallbacks {
  std::function<void(const HandleFrame&)> on_handle_frame;    // 手柄该换成这一帧
  std::function<void(const Announcement&)> on_announcement;   // 说这句话
  std::function<void(ViewMode)> on_mode_changed;              // 现在换成了这张图
  std::function<void(const std::string& target)> on_find_target;  // 开始找 target；空串 = 停
  std::function<void()> on_help_request;                          // 用户说了"求助"
  std::function<void(const std::string& reason)> on_handle_unavailable;  // 当前模式没有可显示的画面（比如没有出行图），reason 给界面看
  std::function<void(bool)> on_stair_alignment;   // 进入（true）/退出（false）对准楼梯，楼梯模块可据此开关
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
  virtual void on_stair_update(const StairUpdate& update) = 0;
  virtual void on_hazard(const HazardAlert& alert) = 0;  // HazardAlert 见 types.h
  // 相机停了或重连：丢掉手里所有感知结果
  virtual void invalidate_perception() = 0;
  // 定时调一下：让过期的结果按 max_data_age_ns 失效
  virtual void tick() = 0;
};

// 实现的一方要写的
std::unique_ptr<Session> make_session(const Config& config);
std::unique_ptr<Session> make_session(const Config& config, SessionOptions options);

}  // namespace lingtouch
