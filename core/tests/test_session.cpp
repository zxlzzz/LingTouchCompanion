#include "lingtouch/session.h"
#include "test_harness.h"
#include <atomic>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <thread>

using namespace lingtouch;
using K=UserCommand::Kind;

namespace {
struct Harness {
  int64_t now=10000000000LL;
  std::vector<HandleFrame> frames;
  std::vector<std::string> speech, targets, unavailable;
  std::vector<ViewMode> modes;
  std::vector<bool> align;
  int help_requests=0;
  std::unique_ptr<Session> session;
  explicit Harness(bool height_policy=false) {
    SessionOptions options;
    options.now_ns=[this]{return now;};
    (void)height_policy;
    session=make_session(default_config().value(),options);
    SessionCallbacks cb;
    cb.on_handle_frame=[this](const HandleFrame& f){frames.push_back(f);};
    cb.on_announcement=[this](const Announcement& a){speech.push_back(a.text);};
    cb.on_mode_changed=[this](ViewMode m){modes.push_back(m);};
    cb.on_find_target=[this](const std::string& t){targets.push_back(t);};
    cb.on_handle_unavailable=[this](const std::string& t){unavailable.push_back(t);};
    cb.on_stair_alignment=[this](bool a){align.push_back(a);};
    cb.on_help_request=[this]{++help_requests;};
    LT_CHECK(session->start(cb));
  }
  OccupancyGrid travel() const {
    OccupancyGrid grid;
    grid.source_frame_id=1;grid.capture_time_ns=now;grid.status=GridStatus::kOk;
    grid.cells.fill(CellState::kFree);
    grid.cells[cell_index(5,0)]=CellState::kOccupied;
    grid.cells[cell_index(2,4)]=CellState::kUnknown;
    return grid;
  }
  HandleFrame decoded(UnknownCellPolicy policy=UnknownCellPolicy::kFlat,int cap=60) {
    LT_CHECK(!frames.empty());
    if(frames.empty())return {};
    const auto encoded=encode_pcb12(frames.back(),policy,cap);
    LT_CHECK(encoded);
    return encoded?decode_pcb12(encoded.value().bytes):HandleFrame{};
  }
};
}

LT_TEST(travel_layout_signal_summary_and_unknown_policies) {
  Harness h;
  LT_CHECK(h.modes.size()==1 && h.modes[0]==ViewMode::kTravel);
  LT_CHECK(h.speech.empty());
  auto grid=h.travel();h.session->on_travel_grid(grid);
  auto frame=h.decoded();
  LT_CHECK(frame.main[cell_index(5,0)]==Dot::kRaised);
  LT_CHECK(frame.main[cell_index(2,4)]==Dot::kFlat);
  LT_CHECK(frame.signal[signal_index(1,0)]==Dot::kRaised);
  LT_CHECK(frame.signal[signal_index(0,1)]==Dot::kFlat);
  frame=h.decoded(UnknownCellPolicy::kRaised);
  LT_CHECK(frame.main[cell_index(2,4)]==Dot::kRaised);
  LT_CHECK(frame.signal[signal_index(0,1)]==Dot::kRaised);
  grid.cells.fill(CellState::kUnknown);grid.capture_time_ns=++h.now;
  grid.status=GridStatus::kGroundFitFailed;h.session->on_travel_grid(grid);
  frame=h.decoded(UnknownCellPolicy::kRaised,20);
  int raised=0;for(auto d:frame.main)raised+=d==Dot::kRaised;for(auto d:frame.signal)raised+=d==Dot::kRaised;
  LT_CHECK(raised==20);
}
LT_TEST(height_main_row_order_with_explicit_test_signal_policy) {
  Harness h(true);
  HeightGrid grid;grid.capture_time_ns=h.now;grid.status=GridStatus::kOk;grid.cells.fill(CellState::kFree);
  grid.cells[cell_index(0,0)]=CellState::kOccupied;grid.cells[cell_index(5,8)]=CellState::kUnknown;
  h.session->on_height_grid(grid);h.session->submit({K::kShowHeight,{}});
  auto frame=h.decoded(UnknownCellPolicy::kRaised);
  LT_CHECK(frame.main[cell_index(0,0)]==Dot::kRaised);
  LT_CHECK(frame.main[cell_index(5,8)]==Dot::kRaised);
  for(auto d:frame.signal)LT_CHECK(d==Dot::kFlat);
}
LT_TEST(height_signal_uses_upstream_flat_rule_by_default) {
  Harness h;
  HeightGrid grid;grid.capture_time_ns=h.now;grid.status=GridStatus::kOk;
  h.session->on_height_grid(grid);h.session->submit({K::kShowHeight,{}});
  LT_CHECK(!h.frames.empty());auto frame=h.decoded();
  for(auto d:frame.signal)LT_CHECK(d==Dot::kFlat);
}
LT_TEST(find_near_view_far_speech_interval_and_target_isolation) {
  Harness h;h.session->submit({K::kFind,"杯子"});
  const auto initial_speech=h.speech.size();
  FindUpdate f;f.target="杯子";f.state=FindState::kLocated;f.distance_m=2;f.bearing_deg=25;f.capture_time_ns=h.now;
  h.session->on_find_update(f);LT_CHECK(h.speech.size()==initial_speech+1);
  auto far=h.decoded();for(auto d:far.main)LT_CHECK(d==Dot::kFlat);for(auto d:far.signal)LT_CHECK(d==Dot::kFlat);
  h.now+=1000000000LL;f.capture_time_ns=h.now;h.session->on_find_update(f);LT_CHECK(h.speech.size()==initial_speech+1);
  h.now+=2000000000LL;f.capture_time_ns=h.now;h.session->on_find_update(f);LT_CHECK(h.speech.size()==initial_speech+2);
  ++h.now;f.capture_time_ns=h.now;f.state=FindState::kReachable;f.distance_m=0.8;f.close_view[cell_index(1,3)]=Dot::kRaised;
  h.session->on_find_update(f);auto frame=h.decoded();
  LT_CHECK(frame.main[cell_index(1,3)]==Dot::kRaised);for(auto d:frame.signal)LT_CHECK(d==Dot::kFlat);
  h.session->submit({K::kFind,"钥匙"});
  const auto before=h.frames.size();++h.now;f.capture_time_ns=h.now;h.session->on_find_update(f);
  LT_CHECK(h.frames.size()==before);LT_CHECK(h.targets.back()=="钥匙");
  h.session->submit({K::kStopFind,{}});LT_CHECK(h.session->mode()==ViewMode::kTravel && h.targets.back().empty());
}
LT_TEST(find_recognition_position_and_shape_are_distinct) {
  Harness h;
  h.session->submit({K::kFind,"水杯"});
  LT_CHECK(h.speech.back()=="正在寻找水杯");
  FindUpdate f;
  f.target="水杯";f.distance_m=0.6;f.bearing_deg=25;f.close_view[5]=Dot::kRaised;
  auto send=[&](FindState state) {
    f.state=state;f.capture_time_ns=++h.now;h.session->on_find_update(f);
  };
  send(FindState::kDetected);
  LT_CHECK(h.speech.back()=="看到水杯了，暂时无法确定距离");
  LT_CHECK(h.decoded().main[5]==Dot::kFlat);
  const auto count=h.speech.size();
  send(FindState::kDetected);LT_CHECK(h.speech.size()==count);
  send(FindState::kLocated);
  LT_CHECK(h.speech.back()=="右前方约0.6米有水杯");
  LT_CHECK(h.decoded().main[5]==Dot::kFlat);
  send(FindState::kReachable);
  LT_CHECK(h.speech.back()=="已靠近水杯");
  LT_CHECK(h.decoded().main[5]==Dot::kRaised);
  const auto near_count=h.speech.size();
  send(FindState::kDetected);
  LT_CHECK(h.decoded().main[5]==Dot::kFlat && h.speech.size()==near_count);
  send(FindState::kLocated);
  send(FindState::kDetected);
  LT_CHECK(h.speech.size()==near_count);
  h.session->submit({K::kFind,"水杯"});
  LT_CHECK(h.speech.back()=="看到水杯了，暂时无法确定距离");
  send(FindState::kNotSeen);
  h.session->submit({K::kFind,"水杯"});
  LT_CHECK(h.speech.back()=="暂时还没看到水杯");
}
LT_TEST(find_brief_depth_loss_does_not_queue_a_second_near_announcement) {
  Harness h;
  h.session->submit({K::kFind,"水杯"});
  FindUpdate f;
  f.target="水杯";f.distance_m=0.6;f.close_view[5]=Dot::kRaised;
  auto send=[&](FindState state) {
    h.now+=100000000LL;
    f.state=state;f.capture_time_ns=h.now;h.session->on_find_update(f);
  };
  send(FindState::kReachable);
  LT_CHECK(h.speech.back()=="已靠近水杯");
  send(FindState::kDetected);
  LT_CHECK(h.decoded().main[5]==Dot::kFlat);
  const auto before_recovery=h.speech.size();
  for(int i=0;i<32;++i) send(FindState::kReachable);
  LT_CHECK(h.decoded().main[5]==Dot::kRaised);
  LT_CHECK(h.speech.size()==before_recovery);
  // 真正离开再靠近，仍应提示。
  f.distance_m=2;send(FindState::kLocated);
  f.distance_m=0.6;send(FindState::kReachable);
  LT_CHECK(h.speech.size()==before_recovery+2 && h.speech.back()=="已靠近水杯");
}
LT_TEST(find_unreliable_or_expired_near_update_cannot_raise_dots) {
  Harness h;h.session->submit({K::kFind,"手机"});
  FindUpdate f;f.target="手机";f.state=FindState::kReachable;
  auto send=[&] { f.capture_time_ns=++h.now;h.session->on_find_update(f); };
  f.distance_m=0.5;send();
  LT_CHECK(h.speech.back()=="正前方约0.5米有手机");
  f.close_view[2]=Dot::kRaised;f.distance_m=0.81;send();
  LT_CHECK(h.decoded().main[2]==Dot::kFlat);
  f.distance_m=0;send();
  LT_CHECK(h.speech.back()=="看到手机了，暂时无法确定距离");
  LT_CHECK(h.decoded().main[2]==Dot::kFlat);
  const auto before=h.speech.size();
  h.session->on_hazard({true,HazardKind::kOncoming,0,h.now});
  f.distance_m=0.6;send();
  LT_CHECK(h.speech.size()==before && h.decoded().main[2]==Dot::kFlat);
  for(auto dot:h.decoded().signal)LT_CHECK(dot==Dot::kRaised);
  h.session->on_hazard({false,HazardKind::kOncoming,0,++h.now});
  LT_CHECK(h.decoded().main[2]==Dot::kRaised);
  h.now+=4000000000LL;h.session->tick();
  LT_CHECK(h.decoded().main[2]==Dot::kFlat);
}
LT_TEST(hazard_overrides_every_view_and_restores_latest_current_view) {
  Harness h(true);h.session->on_travel_grid(h.travel());
  h.session->on_hazard({true,HazardKind::kOncoming,0,h.now});auto frame=h.decoded();
  for(auto d:frame.main)LT_CHECK(d==Dot::kFlat);for(auto d:frame.signal)LT_CHECK(d==Dot::kRaised);
  HeightGrid height;height.capture_time_ns=h.now;height.status=GridStatus::kOk;height.cells.fill(CellState::kFree);
  height.cells[7]=CellState::kOccupied;h.session->on_height_grid(height);h.session->submit({K::kShowHeight,{}});
  frame=h.decoded();for(auto d:frame.signal)LT_CHECK(d==Dot::kRaised);
  h.session->on_hazard({false,HazardKind::kOncoming});frame=h.decoded();LT_CHECK(frame.main[7]==Dot::kRaised);
  for(auto d:frame.signal)LT_CHECK(d==Dot::kFlat);LT_CHECK(h.session->mode()==ViewMode::kHeight);
}
LT_TEST(stairs_use_producer_alignment_and_encode_extension_line) {
  Harness h;h.session->submit({K::kAlignStairs,{}});LT_CHECK(h.align.back());
  StairUpdate s;s.capture_time_ns=h.now;s.seen=true;s.face_deg=-30;
  h.session->on_stair_update(s);for(auto d:h.decoded().main)LT_CHECK(d==Dot::kFlat);LT_CHECK(h.speech.back().find("左")!=std::string::npos);
  ++h.now;s.capture_time_ns=h.now;s.face_deg=0;s.run_deg=0;
  h.session->on_stair_update(s);auto frame=h.decoded();
  for(int r=0;r<6;++r)for(int c=0;c<9;++c)LT_CHECK(frame.main[cell_index(r,c)]==(c==4?Dot::kRaised:Dot::kFlat));
  for(auto d:frame.signal)LT_CHECK(d==Dot::kFlat);
  ++h.now;s.capture_time_ns=h.now;s.run_deg=90;h.session->on_stair_update(s);frame=h.decoded();
  for(int c=0;c<9;++c)LT_CHECK(frame.main[cell_index(5,c)]==(c>=4?Dot::kRaised:Dot::kFlat));
  h.session->submit({K::kStopAlign,{}});LT_CHECK(h.session->mode()==ViewMode::kTravel && !h.align.back());
}
LT_TEST(stair_background_speech_contains_only_supplied_fields) {
  Harness h;StairUpdate s;s.capture_time_ns=h.now;s.seen=true;s.going_up=false;s.step_count=7;s.distance_m=2;s.bearing_deg=-20;
  h.session->on_stair_update(s);LT_CHECK(h.session->mode()==ViewMode::kTravel);
  LT_CHECK(h.speech.back().find("下行")!=std::string::npos && h.speech.back().find("7级")!=std::string::npos);
}
LT_TEST(describe_actual_grid) {
  Harness h;auto grid=h.travel();h.session->on_travel_grid(grid);h.session->submit({K::kWhatsAhead,{}});
  LT_CHECK(h.speech.back().find("左前方")!=std::string::npos && h.speech.back().find("障碍")!=std::string::npos);
  LT_CHECK(h.speech.back().find("看不清")!=std::string::npos);
  h.now+=4000000000LL;h.session->submit({K::kWhatsAhead,{}});
  LT_CHECK(h.speech.back().find("可靠")!=std::string::npos);
}
LT_TEST(tick_invalidates_stale_frames_and_old_results_cannot_restore_them) {
  Harness h;auto grid=h.travel();h.session->on_travel_grid(grid);
  h.now+=4000000000LL;h.session->tick();LT_CHECK(!h.unavailable.empty());
  const auto before=h.frames.size();h.session->on_travel_grid(grid);LT_CHECK(h.frames.size()==before);
  h.session->invalidate_perception();h.session->on_travel_grid(grid);LT_CHECK(h.frames.size()==before);
}
LT_TEST(button_repeat_help_and_stop_lifecycle) {
  Harness h;h.session->submit({K::kHandleButton,{}});LT_CHECK(h.session->mode()==ViewMode::kHeight);
  h.session->submit({K::kHandleButton,{}});LT_CHECK(h.session->mode()==ViewMode::kTravel);
  h.session->say("测试播报");h.session->submit({K::kRepeat,{}});LT_CHECK(h.speech.back()=="测试播报");
  h.session->submit({K::kHelp,{}});LT_CHECK(h.speech.back().find("可以说")!=std::string::npos);
  LT_CHECK(h.help_requests==1);
  const auto speech=h.speech.size(), modes=h.modes.size(), frames=h.frames.size();h.session->stop();
  h.session->say("不会播报");h.session->submit({K::kShowHeight,{}});h.session->on_travel_grid(h.travel());h.session->on_hazard({true,HazardKind::kOncoming,0,h.now});
  LT_CHECK(h.speech.size()==speech && h.modes.size()==modes && h.frames.size()==frames);
}
LT_TEST(reentrant_stop_and_mode_change_drop_queued_old_callbacks) {
  auto s=make_session(default_config().value());SessionCallbacks cb;int frames=0, modes=0;
  cb.on_mode_changed=[&](ViewMode){++modes;s->stop();};cb.on_handle_frame=[&](const HandleFrame&){++frames;};
  LT_CHECK(s->start(cb));s->submit({K::kShowHeight,{}});LT_CHECK(modes==1 && frames==0);
}
LT_TEST(reentrant_mode_change_still_cancels_old_producer) {
  auto s=make_session(default_config().value());SessionCallbacks cb;std::vector<std::string> targets;
  cb.on_find_target=[&](const std::string& target){targets.push_back(target);};
  cb.on_mode_changed=[&](ViewMode mode){if(mode==ViewMode::kHeight)s->submit({K::kShowTravel,{}});};
  s->start(cb);s->submit({K::kFind,"杯子"});s->submit({K::kShowHeight,{}});
  LT_CHECK(targets.size()==2 && targets.back().empty());LT_CHECK(s->mode()==ViewMode::kTravel);
}
LT_TEST(restarted_same_target_rejects_previous_task_capture) {
  Harness h;h.session->submit({K::kFind,"杯子"});
  FindUpdate f;f.target="杯子";f.state=FindState::kReachable;f.distance_m=0.5;f.close_view[0]=Dot::kRaised;f.capture_time_ns=h.now;
  h.session->submit({K::kStopFind,{}});++h.now;h.session->submit({K::kFind,"杯子"});
  const auto before=h.frames.size();h.session->on_find_update(f);LT_CHECK(h.frames.size()==before);
}
LT_TEST(upstream_mode_speech_sw1_and_cancel_alignment_rules) {
  Harness h;h.session->on_travel_grid(h.travel());
  h.session->submit({K::kShowHeight,{}});
  LT_CHECK(std::find(h.speech.begin(),h.speech.end(),"已切到高度图")!=h.speech.end());
  h.session->submit({K::kAlignStairs,{}});h.session->submit({K::kStopAlign,{}});
  LT_CHECK(h.session->mode()==ViewMode::kTravel);
  h.session->submit({K::kFind,"杯子"});h.session->submit({K::kHandleButton,{}});
  LT_CHECK(h.session->mode()==ViewMode::kTravel && h.targets.back().empty());
  h.session->submit({K::kAlignStairs,{}});h.session->submit({K::kHandleButton,{}});
  LT_CHECK(h.session->mode()==ViewMode::kTravel && !h.align.back());
}
LT_TEST(upstream_stair_input_background_dedup_and_ahead_description) {
  Harness h;h.session->on_travel_grid(h.travel());
  StairUpdate s;s.capture_time_ns=h.now;s.seen=true;s.going_up=false;s.step_count=6;s.distance_m=1.5;s.bearing_deg=-20;s.face_deg=-12;
  h.session->on_stair_update(s);const auto reports=h.speech.size();
  LT_CHECK(h.speech.back().find("6级")!=std::string::npos);
  for(int i=0;i<4;++i){h.now+=1000000000LL;h.session->on_travel_grid(h.travel());s.capture_time_ns=h.now;h.session->on_stair_update(s);}
  LT_CHECK(h.speech.size()==reports);
  h.session->submit({K::kWhatsAhead,{}});LT_CHECK(h.speech.back().find("下行楼梯")!=std::string::npos);
  h.session->submit({K::kAlignStairs,{}});for(auto d:h.decoded().main)LT_CHECK(d==Dot::kFlat);
  s.capture_time_ns=++h.now;s.face_deg=0;s.run_deg=0;h.session->on_stair_update(s);
  for(int r=0;r<6;++r)LT_CHECK(h.decoded().main[cell_index(r,4)]==Dot::kRaised);
  s.capture_time_ns=++h.now;s.seen=false;h.session->on_stair_update(s);
  for(auto d:h.decoded().main)LT_CHECK(d==Dot::kFlat);
}
LT_TEST(upstream_hazard_kind_and_old_active_result_are_rejected) {
  Harness h;h.session->on_travel_grid(h.travel());
  h.session->on_hazard({true,static_cast<HazardKind>(0),0,h.now});LT_CHECK(h.decoded().main[cell_index(5,0)]==Dot::kRaised);
  h.session->on_hazard({true,HazardKind::kOncoming,0,h.now-4000000000LL});LT_CHECK(h.decoded().main[cell_index(5,0)]==Dot::kRaised);
  h.session->on_hazard({true,HazardKind::kOncoming,0,h.now});for(auto d:h.decoded().signal)LT_CHECK(d==Dot::kRaised);
}
LT_TEST(stop_waits_for_inflight_callback_and_no_callback_after_return) {
  auto session=make_session(default_config().value());
  std::mutex mutex;std::condition_variable changed;bool entered=false,release=false;std::atomic<int> called{0};
  SessionCallbacks callbacks;
  callbacks.on_announcement=[&](const Announcement&){
    ++called;std::unique_lock<std::mutex> lock(mutex);entered=true;changed.notify_all();changed.wait(lock,[&]{return release;});
  };
  session->start(callbacks);
  std::thread sender([&]{session->say("正在执行的回调");});
  {std::unique_lock<std::mutex> lock(mutex);LT_CHECK(changed.wait_for(lock,std::chrono::seconds(2),[&]{return entered;}));}
  std::atomic<bool> stop_started{false},stop_returned{false};
  std::thread stopper([&]{stop_started=true;session->stop();stop_returned=true;});
  while(!stop_started.load())std::this_thread::yield();
  LT_CHECK(!stop_returned.load());
  {std::lock_guard<std::mutex> lock(mutex);release=true;}changed.notify_all();sender.join();stopper.join();
  session->say("停止后不能回调");LT_CHECK(called.load()==1 && stop_returned.load());
}
LT_TEST_MAIN()
