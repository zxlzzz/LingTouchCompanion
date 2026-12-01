#include "lingtouch/session.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <mutex>
#include <utility>

#include "monotonic_time.h"

namespace lingtouch {
namespace {
constexpr int64_t kReportIntervalNs = 3000000000LL;
constexpr double kPi = 3.14159265358979323846;

const char* direction(double angle) {
  return angle < -10 ? "左前方" : angle > 10 ? "右前方" : "正前方";
}
std::string distance_text(double metres) {
  char out[48];
  std::snprintf(out, sizeof(out), "约%.1f米", metres);
  return out;
}
bool finite_angle(const std::optional<double>& angle) {
  return angle && std::isfinite(*angle) && std::fabs(*angle) <= 180;
}

// 方向线过主阵中心；0 度为前后纵线，90 度为横线。无箭头，不编码上下行。
HandleFrame stair_line(double angle) {
  HandleFrame frame;
  double dx = std::sin(angle * kPi / 180), dy = -std::cos(angle * kPi / 180);
  if (std::fabs(dx) < 1e-9) dx = 0;
  if (std::fabs(dy) < 1e-9) dy = 0;
  for (int i = 0; i <= 1200; ++i) {
    const double t = i / 100.0;
    const int col = static_cast<int>(std::floor(4 + t * dx + .5));
    const int row = static_cast<int>(std::floor(5 + t * dy + .5));
    if (col >= 0 && col < kGridCols && row >= 0 && row < kGridRows)
      frame.main[cell_index(row, col)] = Dot::kRaised;
  }
  return frame;
}

class SessionImpl final : public Session {
 public:
  explicit SessionImpl(SessionOptions options) : options_(std::move(options)) {
    if (!options_.now_ns) options_.now_ns = monotonic_time_ns;
  }

  Status start(SessionCallbacks callbacks) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (options_.max_data_age_ns <= 0) return Status::failure("Session 数据有效期必须大于零");
    if (!std::isfinite(options_.stair_face_tolerance_deg) || options_.stair_face_tolerance_deg < 0)
      return Status::failure("楼梯对准容差必须为非负有限值");
    stop_locked();
    callbacks_ = std::move(callbacks);
    active_ = true;
    mode_ = ViewMode::kTravel;
    last_announcement_.clear();
    ++revision_;
    mode_event();
    flush();
    return Status::success();
  }

  void stop() override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    stop_locked();
  }
  ViewMode mode() const override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return mode_;
  }

  void submit(const UserCommand& command) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!active_) return;
    using K = UserCommand::Kind;
    switch (command.kind) {
      case K::kHandleButton:
        if (mode_ == ViewMode::kTravel) switch_mode(ViewMode::kHeight);
        else if (mode_ == ViewMode::kHeight) switch_mode(ViewMode::kTravel);
        else switch_mode(ViewMode::kTravel);
        break;
      case K::kShowTravel: switch_mode(ViewMode::kTravel); break;
      case K::kShowHeight: switch_mode(ViewMode::kHeight); break;
      case K::kFind:
        if (command.target.empty() || command.target.size() > 192) {
          announce("请说出要找的东西");
          break;
        }
        switch_mode(ViewMode::kFind, command.target);
        break;
      case K::kStopFind:
        if (mode_ == ViewMode::kFind) switch_mode(ViewMode::kTravel);
        break;
      case K::kAlignStairs:
        if (mode_ != ViewMode::kStairAlign) {
          switch_mode(ViewMode::kStairAlign);
        }
        break;
      case K::kStopAlignStairs:
        if (mode_ == ViewMode::kStairAlign) switch_mode(ViewMode::kTravel);
        break;
      case K::kDescribeAhead: describe(); break;
      case K::kRepeat:
        announce(last_announcement_.empty() ? "还没有可重复的播报" : last_announcement_);
        break;
      case K::kHelp:
        if (callbacks_.on_help_request) enqueue(callbacks_.on_help_request, false);
        announce("可以说切到出行图、看高度、找某样东西、不找了、帮我对准楼梯、不用对准了、前面有什么或再说一遍");
        break;
      default: announce("这条指令暂不支持"); break;
    }
    flush();
  }

  void say(const std::string& text) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!active_ || text.empty()) return;
    announce(text);
    flush();
  }

  void on_travel_grid(const OccupancyGrid& grid) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!active_ || !fresh(grid.capture_time_ns) ||
        (travel_ && grid.capture_time_ns <= travel_->capture_time_ns)) return;
    travel_ = grid;
    render();
    flush();
  }
  void on_height_grid(const HeightGrid& grid) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!active_ || !fresh(grid.capture_time_ns) ||
        (height_ && grid.capture_time_ns <= height_->capture_time_ns)) return;
    height_ = grid;
    render();
    flush();
  }
  void on_find_update(const FindUpdate& update) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!active_ || mode_ != ViewMode::kFind || update.target != target_ ||
        update.capture_time_ns < find_started_ns_ ||
        !fresh(update.capture_time_ns) ||
        (find_ && update.capture_time_ns <= find_->capture_time_ns)) return;
    find_ = update;
    render();
    if (!hazard_ && update.seen && !update.within_reach && std::isfinite(update.bearing_deg) &&
        std::fabs(update.bearing_deg) <= 180 && std::isfinite(update.distance_m) && update.distance_m > 0 &&
        (last_find_report_ == 0 || now() - last_find_report_ >= kReportIntervalNs)) {
      last_find_report_ = now();
      announce(std::string(direction(update.bearing_deg)) + distance_text(update.distance_m) + "有" + target_);
    }
    flush();
  }
  void on_hazard(const HazardAlert& alert) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!active_ || alert.kind != HazardKind::kOncoming ||
        (alert.capture_time_ns > 0 && alert.capture_time_ns < last_hazard_capture_ns_) ||
        (alert.active && !fresh(alert.capture_time_ns))) return;
    last_hazard_capture_ns_ = std::max(last_hazard_capture_ns_,alert.capture_time_ns);
    hazard_ = alert.active;
    render();
    flush();
  }
  void on_stair_update(const StairUpdate& update) override {
    SessionStairUpdate value;
    value.source_frame_id=update.source_frame_id;value.capture_time_ns=update.capture_time_ns;
    value.seen=update.seen;value.ascending=update.going_up;
    if(update.step_count>0)value.steps=update.step_count;
    value.bearing_deg=update.bearing_deg;value.distance_m=update.distance_m;
    value.turn_right_deg=update.face_deg;value.extension_heading_deg=update.run_deg;
    value.aligned=std::isfinite(update.face_deg) && std::fabs(update.face_deg)<=options_.stair_face_tolerance_deg;
    on_stairs(value);
  }
  void on_stairs(const SessionStairUpdate& update) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!active_ || !fresh(update.capture_time_ns) ||
        (stairs_ && update.capture_time_ns <= stairs_->capture_time_ns)) return;
    const bool alignment_changed = !stairs_ || stairs_->aligned != update.aligned;
    const bool new_flight = !stairs_ || !stairs_->seen || !fresh(stairs_->capture_time_ns);
    stairs_ = update;
    render();
    if (update.seen && ((mode_ == ViewMode::kStairAlign &&
        (last_stair_report_ == 0 || alignment_changed || now() - last_stair_report_ >= kReportIntervalNs)) ||
        ((mode_ == ViewMode::kTravel || mode_ == ViewMode::kHeight) && new_flight))) {
      last_stair_report_ = now();
      if (mode_ == ViewMode::kStairAlign) {
        if (update.aligned) announce("已正对楼梯");
        else if (finite_angle(update.turn_right_deg)) {
          char text[96];
          std::snprintf(text, sizeof(text), "请向%s转约%.0f度", *update.turn_right_deg < 0 ? "左" : "右",
                        std::fabs(*update.turn_right_deg));
          announce(text);
        }
      } else {
        std::string text = finite_angle(update.bearing_deg) ? direction(*update.bearing_deg) : "前方";
        if (update.distance_m && std::isfinite(*update.distance_m) && *update.distance_m > 0)
          text += distance_text(*update.distance_m);
        text += "有";
        if (update.ascending) text += *update.ascending ? "上行" : "下行";
        text += "楼梯";
        if (update.steps && *update.steps > 0) text += "，大约" + std::to_string(*update.steps) + "级";
        announce(text);
      }
    }
    flush();
  }
  void on_scene(const SessionSceneUpdate& scene) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (active_ && fresh(scene.capture_time_ns) && (!scene_ || scene.capture_time_ns > scene_->capture_time_ns))
      scene_ = scene;
  }
  void invalidate_perception() override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    clear_inputs();
    if (active_) { render(); flush(); }
  }
  void tick() override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (active_) { render(); flush(); }
  }

 private:
  using Event = std::function<void()>;
  int64_t now() const { return options_.now_ns(); }
  bool fresh(int64_t time) const {
    const int64_t n = now();
    return time > 0 && time <= n && n - time <= options_.max_data_age_ns;
  }
  void clear_inputs() {
    travel_.reset(); height_.reset(); find_.reset(); stairs_.reset(); scene_.reset();
    last_find_report_ = last_stair_report_ = 0;
  }
  void stop_locked() {
    active_ = false; ++generation_; ++revision_; events_.clear(); callbacks_ = {};last_hazard_capture_ns_=0;
    clear_inputs(); target_.clear(); hazard_ = false; last_frame_.reset(); unavailable_.clear();
  }
  void enqueue(Event event, bool view_bound = true) {
    const uint64_t generation = generation_, revision = revision_;
    events_.push_back([this, generation, revision, view_bound, event = std::move(event)] {
      if (active_ && generation == generation_ && (!view_bound || revision == revision_)) event();
    });
  }
  void flush() {
    if (dispatching_) return;
    dispatching_ = true;
    struct Reset { bool& flag; ~Reset() { flag = false; } } reset{dispatching_};
    while (!events_.empty()) {
      Event event = std::move(events_.front()); events_.pop_front(); event();
    }
  }
  void mode_event() {
    const auto cb = callbacks_.on_mode_changed;
    const ViewMode mode = mode_;
    if (cb) enqueue([cb, mode] { cb(mode); });
  }
  void announce(std::string text) {
    if (text.empty()) return;
    const auto cb = callbacks_.on_announcement;
    const Announcement a{std::move(text), now()};
    if (cb) enqueue([this, cb, a] { last_announcement_ = a.text; cb(a); });
  }
  void switch_mode(ViewMode mode, const std::string& target = {}) {
    if (mode_ == mode && target_ == target) { render(true); return; }
    const bool stop_find = mode_ == ViewMode::kFind;
    const bool stop_stair = mode_ == ViewMode::kStairAlign;
    mode_ = mode; target_ = target; find_.reset(); last_find_report_ = 0;
    find_started_ns_ = now();
    ++revision_; last_frame_.reset(); unavailable_.clear();
    mode_event();
    const auto f = callbacks_.on_find_target;
    const auto s = callbacks_.on_stair_alignment;
    if (stop_find && f) enqueue([f] { f(""); }, false);
    if (stop_stair && s) enqueue([s] { s(false); }, false);
    if (mode == ViewMode::kFind && f) enqueue([f, target] { f(target); });
    if (mode == ViewMode::kStairAlign && s) enqueue([s] { s(true); });
    if (options_.announce_mode_changes) {
      if (mode == ViewMode::kTravel) announce("已切到出行图");
      else if (mode == ViewMode::kHeight) announce("已切到高度图");
      else if (mode == ViewMode::kFind) announce("正在寻找" + target);
      else announce("开始对准楼梯");
    }
    render(true);
  }
  void unavailable(const std::string& reason, bool requested = false) {
    const bool had_frame = last_frame_.has_value();
    last_frame_.reset();
    if (unavailable_ != reason) {
      unavailable_ = reason;
      const auto cb = callbacks_.on_handle_unavailable;
      if (cb) enqueue([cb, reason] { cb(reason); });
    }
    if (requested) {
      if (mode_ == ViewMode::kTravel) announce("暂时没有可用的出行图，请检查相机连接");
      else if (mode_ == ViewMode::kHeight) announce("高度图暂时不可用");
      else if (mode_ == ViewMode::kFind) announce("暂时还没看到" + target_);
      else announce("暂时没有可用的楼梯对准结果");
    } else if (had_frame) announce("当前感知数据暂时不可用");
  }
  void publish(const HandleFrame& frame) {
    unavailable_.clear();
    if (last_frame_ && frame.main == last_frame_->main && frame.signal == last_frame_->signal) return;
    last_frame_ = frame;
    const auto cb = callbacks_.on_handle_frame;
    if (cb) enqueue([cb, frame] { cb(frame); });
  }
  void render(bool requested = false) {
    HandleFrame frame;
    if (hazard_) { frame.signal.fill(Dot::kRaised); publish(frame); return; }
    if (mode_ == ViewMode::kTravel) {
      if (!travel_ || !fresh(travel_->capture_time_ns) || travel_->status == GridStatus::kNoFrame ||
          travel_->status == GridStatus::kNoCalibration) { unavailable("暂无有效出行图",requested); return; }
      publish(travel_frame(travel_->cells));
    } else if (mode_ == ViewMode::kHeight) {
      if (!height_ || !fresh(height_->capture_time_ns)) { unavailable("高度图感知结果尚未就绪",requested); return; }
      if (height_->status == GridStatus::kNoFrame || height_->status == GridStatus::kNoCalibration) {
        unavailable("暂无有效高度图",requested); return;
      }
      frame.main = travel_frame(height_->cells).main; publish(frame);
    } else if (mode_ == ViewMode::kFind) {
      if (!find_ || !fresh(find_->capture_time_ns) || !find_->seen || !find_->within_reach) {
        publish(frame);
        if(requested && (!find_ || !fresh(find_->capture_time_ns) || !find_->seen))announce("暂时还没看到"+target_);
        return;
      }
      frame.main = find_->close_view; publish(frame);
    } else {
      if (!stairs_ || !fresh(stairs_->capture_time_ns) || !stairs_->seen) {
        publish(frame);if(requested)announce("暂时没有可用的楼梯对准结果");return;
      }
      if (!stairs_->aligned || !finite_angle(stairs_->extension_heading_deg)) { publish(frame);return; }
      publish(stair_line(*stairs_->extension_heading_deg));
    }
  }
  void describe() {
    const auto stair_text=[&]() {
      if(!stairs_ || !stairs_->seen || !fresh(stairs_->capture_time_ns))return std::string();
      std::string text=finite_angle(stairs_->bearing_deg)?direction(*stairs_->bearing_deg):"前方";
      if(stairs_->distance_m && std::isfinite(*stairs_->distance_m) && *stairs_->distance_m>0)text+=distance_text(*stairs_->distance_m);
      text+="有";if(stairs_->ascending)text+=*stairs_->ascending?"上行":"下行";text+="楼梯";
      if(stairs_->steps && *stairs_->steps>0)text+="，大约"+std::to_string(*stairs_->steps)+"级";
      return text;
    }();
    if (!travel_ || !fresh(travel_->capture_time_ns) || travel_->status != GridStatus::kOk) {
      announce(stair_text.empty()?"暂时没有可靠的前方感知结果":stair_text); return;
    }
    if (scene_ && scene_->source_frame_id == travel_->source_frame_id && fresh(scene_->capture_time_ns)) {
      std::string text;
      size_t count = 0;
      for (const auto& object : scene_->observations) {
        if (!std::isfinite(object.bearing_deg) || std::fabs(object.bearing_deg) > 90 ||
            !std::isfinite(object.distance_m) || object.distance_m <= 0 || object.label.empty()) continue;
        if (!text.empty()) text += "；";
        text += std::string(direction(object.bearing_deg)) + distance_text(object.distance_m) + "有" + object.label;
        if (++count == 3) break;
      }
      if (!text.empty()) { if(!stair_text.empty())text+="；"+stair_text;announce(text); return; }
    }
    double nearest[3] = {0, 0, 0};
    bool unknown = false;
    for (int row = 0; row < kGridRows; ++row) for (int col = 0; col < kGridCols; ++col) {
      const auto cell = travel_->cells[cell_index(row, col)];
      unknown = unknown || cell == CellState::kUnknown;
      if (cell != CellState::kOccupied) continue;
      const double x = kGridXMinM + (col + .5) * kCellSizeM;
      const double y = kGridYMinM + (kGridRows - row - .5) * kCellSizeM;
      const double distance = std::sqrt(x*x + y*y);
      const int side = col / 3;
      if (nearest[side] == 0 || distance < nearest[side]) nearest[side] = distance;
    }
    const char* names[] = {"左前方", "正前方", "右前方"};
    std::string text;
    for (int side = 0; side < 3; ++side) if (nearest[side] > 0) {
      if (!text.empty()) text += "；";
      text += std::string(names[side]) + distance_text(nearest[side]) + "有障碍";
    }
    if (text.empty()) text = "当前观察范围内暂未检测到障碍";
    if (unknown) text += "；部分区域暂时看不清";
    if (!stair_text.empty()) text += "；"+stair_text;
    announce(text);
  }

  SessionOptions options_;
  mutable std::recursive_mutex mutex_;
  SessionCallbacks callbacks_;
  bool active_ = false, hazard_ = false, dispatching_ = false;
  uint64_t generation_ = 0, revision_ = 0;
  ViewMode mode_ = ViewMode::kTravel;
  std::string target_, last_announcement_, unavailable_;
  std::optional<OccupancyGrid> travel_;
  std::optional<HeightGrid> height_;
  std::optional<FindUpdate> find_;
  std::optional<SessionStairUpdate> stairs_;
  std::optional<SessionSceneUpdate> scene_;
  std::optional<HandleFrame> last_frame_;
  int64_t last_find_report_ = 0, last_stair_report_ = 0;
  int64_t find_started_ns_ = 0;
  int64_t last_hazard_capture_ns_ = 0;
  std::deque<Event> events_;
};
}  // namespace

std::unique_ptr<Session> make_session(const Config& config) { return make_session(config, {}); }
std::unique_ptr<Session> make_session(const Config& config, SessionOptions options) {
  (void)config;  // 感知与触点参数仍由各自的模块使用，不在调度层另设默认值。
  return std::make_unique<SessionImpl>(std::move(options));
}
}  // namespace lingtouch
