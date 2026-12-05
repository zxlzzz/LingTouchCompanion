#include "lingtouch/recording.h"
#include "lingtouch/engine.h"
#include "lingtouch/report_json.h"
#include "../../apps/common/debug_recording.h"
#include "test_harness.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace lingtouch;
namespace fs = std::filesystem;
namespace {
struct Folder {
  fs::path path;
  Folder() {
    static std::atomic<uint64_t> sequence{0};
    const auto root = fs::path(LINGTOUCH_TEST_TMP);
    fs::create_directories(root);
    path = root / (std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(++sequence));
    if (!fs::create_directory(path)) throw std::runtime_error("test folder collision");
  }
  ~Folder() { std::error_code ignored; fs::remove_all(path, ignored); }
};

FrameBundle frame(uint64_t id = 1, int64_t time = 100, bool color = true) {
  FrameBundle out;
  out.depth.frame_id = id; out.depth.capture_time_ns = time;
  out.depth.width = 32; out.depth.height = 24;
  out.depth.intrinsics_id = std::string("depth\0id", 8);
  out.depth.depth_mm.assign(32 * 24, 2100);
  out.depth.depth_mm[0] = 0; out.depth.depth_mm[1] = 65535;
  auto cal = std::make_shared<CameraCalibration>();
  cal->depth.width = 32; cal->depth.height = 24;
  cal->depth.fx = 25.25; cal->depth.fy = 26.5;
  cal->depth.cx = 15.5; cal->depth.cy = 11.5;
  cal->depth.k1 = .125; cal->depth.k2 = -.25; cal->depth.k3 = .0625;
  cal->depth.p1 = -.001; cal->depth.p2 = .002;
  cal->depth.id = "camera-v1"; cal->depth.inferred = false;
  cal->depth_meaning = DepthMeaning::kRadialDistance;
  if (color) {
    out.color = CameraColorFrame{{3, 2}, {255, 216, 0, 1, 99, 255, 217}};
    CameraColorCalibration rgb;
    rgb.intrinsics = cal->depth; rgb.intrinsics.id = "rgb-v1";
    rgb.intrinsics.inferred = true;
    rgb.rgb_from_depth_rotation = {{1,.1,.2,.3,.4,.5,.6,.7,.8}};
    rgb.rgb_from_depth_translation_mm = {{12.25, -.5, 1.75}};
    cal->color = rgb;
  }
  out.calibration = cal;
  return out;
}

// Round-trip fixtures retry only explicitly counted contention drops. The
// concurrent-producer test below exercises drop accounting without retrying.
template <class RecorderLike, class Write>
void accepted(RecorderLike& recorder, bool camera, Write write) {
  for (int attempt = 0; attempt < 100; ++attempt) {
    const auto before = recorder.stats();
    write();
    const auto after = recorder.stats();
    if (camera ? after.frames_dropped == before.frames_dropped :
                 after.imu_notifies_dropped == before.imu_notifies_dropped) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  LT_CHECK(false);
}
void record_frame(Recorder& recorder, const FrameBundle& value) {
  accepted(recorder, true, [&] { recorder.write_frame(value); });
}
void record_imu(Recorder& recorder, const uint8_t* bytes, size_t size, int64_t time) {
  accepted(recorder, false, [&] { recorder.write_imu_notify(bytes, size, time); });
}

std::vector<RecordedItem> read_all(const fs::path& path) {
  auto reader = open_recording(path.u8string());
  LT_CHECK(reader);
  std::vector<RecordedItem> items;
  if (!reader) return items;
  RecordedItem item;
  for (;;) {
    const auto next = reader.value()->next(item);
    LT_CHECK(next);
    if (!next || !next.value()) break;
    items.push_back(item);
  }
  return items;
}

bool same_real(double a, double b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }

void same_intrinsics(const CameraIntrinsics& a, const CameraIntrinsics& b) {
  LT_CHECK(a.width == b.width && a.height == b.height && a.id == b.id && a.inferred == b.inferred);
  LT_CHECK(same_real(a.fx,b.fx) && same_real(a.fy,b.fy) && same_real(a.cx,b.cx) && same_real(a.cy,b.cy));
  LT_CHECK(same_real(a.k1,b.k1) && same_real(a.k2,b.k2) && same_real(a.k3,b.k3));
  LT_CHECK(same_real(a.p1,b.p1) && same_real(a.p2,b.p2));
}

void same_frame(const FrameBundle& a, const FrameBundle& b) {
  LT_CHECK(a.depth.frame_id == b.depth.frame_id && a.depth.capture_time_ns == b.depth.capture_time_ns);
  LT_CHECK(a.depth.width == b.depth.width && a.depth.height == b.depth.height);
  LT_CHECK(a.depth.depth_mm == b.depth.depth_mm && a.depth.intrinsics_id == b.depth.intrinsics_id);
  LT_CHECK(bool(a.color) == bool(b.color));
  if (a.color && b.color) {
    LT_CHECK(a.color->resolution.width == b.color->resolution.width && a.color->resolution.height == b.color->resolution.height);
    LT_CHECK(a.color->jpeg == b.color->jpeg);
  }
  LT_CHECK(bool(a.calibration) == bool(b.calibration));
  if (a.calibration && b.calibration) {
    same_intrinsics(a.calibration->depth,b.calibration->depth);
    LT_CHECK(a.calibration->depth_meaning == b.calibration->depth_meaning);
    LT_CHECK(bool(a.calibration->color) == bool(b.calibration->color));
    if (a.calibration->color && b.calibration->color) {
      same_intrinsics(a.calibration->color->intrinsics,b.calibration->color->intrinsics);
      LT_CHECK(a.calibration->color->rgb_from_depth_rotation == b.calibration->color->rgb_from_depth_rotation);
      LT_CHECK(a.calibration->color->rgb_from_depth_translation_mm == b.calibration->color->rgb_from_depth_translation_mm);
    }
  }
}
}  // namespace

LT_TEST(full_frame_and_raw_imu_round_trip_and_ownership) {
  Folder folder;
  auto recorder = make_recorder();
  const auto config = format_config(default_config().value());
  const std::string note("note\0bytes", 10);
  LT_CHECK(recorder->start(folder.path.u8string(), config, note));
  auto original = frame();
  const auto expected = original;
  record_frame(*recorder, original);
  const uint8_t bytes[] = {0x55,0x61,0,255,9};
  record_imu(*recorder, bytes, sizeof(bytes), 200);
  original.depth.depth_mm.assign(10,123);
  original.color->jpeg.clear();
  auto mutable_cal = std::const_pointer_cast<CameraCalibration>(original.calibration);
  mutable_cal->depth.fx = 99;
  LT_CHECK(recorder->stop());
  auto opened = open_recording(folder.path.u8string());
  LT_CHECK(opened);
  LT_CHECK(opened.value()->info().config_text == config && opened.value()->info().note == note);
  auto items = read_all(folder.path);
  LT_CHECK(items.size() == 2);
  if (items.size() != 2) return;
  // Expected calibration was aliased by the test's shallow copy; restore its original value.
  mutable_cal->depth.fx = 25.25;
  same_frame(expected, items[0].frame);
  LT_CHECK(items[1].imu_notify == std::vector<uint8_t>(bytes,bytes+sizeof(bytes)));
  const auto stats = recorder->stats();
  LT_CHECK(stats.frames_written == 1 && stats.imu_notifies_written == 1);
  LT_CHECK(stats.bytes_written == fs::file_size(folder.path/"recording.ltrec"));
}

LT_TEST(merge_order_is_timestamp_then_frame_then_imu_with_stable_ties) {
  Folder folder; auto recorder = make_recorder();
  LT_CHECK(recorder->start(folder.path.u8string(),"config",""));
  const uint8_t first = 1, second = 2;
  record_frame(*recorder, frame(3,300));
  record_imu(*recorder, &first,1,100);
  record_frame(*recorder, frame(2,200));
  record_imu(*recorder, &first,1,200);
  record_frame(*recorder, frame(1,100));
  record_imu(*recorder, &second,1,200);
  LT_CHECK(recorder->stop());
  const auto items = read_all(folder.path);
  LT_CHECK(items.size() == 6);
  if (items.size() != 6) return;
  LT_CHECK(items[0].kind == RecordedItem::Kind::kFrame && items[0].time_ns == 100);
  LT_CHECK(items[1].kind == RecordedItem::Kind::kImuNotify && items[1].time_ns == 100);
  LT_CHECK(items[2].kind == RecordedItem::Kind::kFrame && items[2].time_ns == 200);
  LT_CHECK(items[3].imu_notify == std::vector<uint8_t>{1});
  LT_CHECK(items[4].imu_notify == std::vector<uint8_t>{2});
  LT_CHECK(items[5].time_ns == 300);
}

LT_TEST(single_modality_empty_notifications_and_nullable_frame_fields) {
  Folder imu_folder;
  auto imu = make_recorder();
  LT_CHECK(imu->start(imu_folder.path.u8string(),"",""));
  record_imu(*imu, nullptr,0,12);
  LT_CHECK(imu->stop());
  const auto only_imu = read_all(imu_folder.path);
  LT_CHECK(only_imu.size() == 1 && only_imu[0].kind == RecordedItem::Kind::kImuNotify && only_imu[0].imu_notify.empty());
  Folder depth_folder;
  auto camera = make_recorder();
  LT_CHECK(camera->start(depth_folder.path.u8string(),"",""));
  auto value = frame(1,15,false); value.calibration.reset();
  record_frame(*camera, value);
  LT_CHECK(camera->stop());
  const auto only_frame = read_all(depth_folder.path);
  LT_CHECK(only_frame.size() == 1);
  if (!only_frame.empty()) same_frame(value,only_frame[0].frame);
}

LT_TEST(start_stop_lifecycle_refuses_overwrite_and_can_restart_in_new_directory) {
  Folder first, second;
  auto recorder = make_recorder();
  recorder->write_frame(frame());
  LT_CHECK(recorder->stats().frames_dropped == 0 && recorder->stop());
  LT_CHECK(recorder->start(first.path.u8string(),"",""));
  LT_CHECK(!recorder->start(second.path.u8string(),"",""));
  record_frame(*recorder, frame());
  LT_CHECK(recorder->stop() && recorder->stop());
  recorder->write_frame(frame());
  LT_CHECK(recorder->stats().frames_written == 1);
  LT_CHECK(!recorder->start(first.path.u8string(),"",""));
  LT_CHECK(recorder->start(second.path.u8string(),"",""));
  LT_CHECK(recorder->stop());
  LT_CHECK(read_all(second.path).empty());
}

LT_TEST(idle_writer_stop_and_restart_does_not_lose_wakeup) {
  auto recorder = make_recorder();
  for (int attempt = 0; attempt < 25; ++attempt) {
    Folder folder;
    LT_CHECK(recorder->start(folder.path.u8string(), "", ""));
    if (attempt % 2) std::this_thread::yield();
    LT_CHECK(recorder->stop());
    LT_CHECK(read_all(folder.path).empty());
  }
}

LT_TEST(oversized_or_invalid_inputs_are_counted_and_nonfinite_bits_round_trip) {
  Folder folder; auto recorder=make_recorder();
  LT_CHECK(recorder->start(folder.path.u8string(),"",""));
  const uint8_t byte=1;
  recorder->write_imu_notify(&byte,64u*1024u*1024u+1u,1);
  recorder->write_imu_notify(nullptr,1,2);
  auto oversized=frame();oversized.depth.intrinsics_id.assign(16u*1024u*1024u+1u,'x');
  recorder->write_frame(oversized);
  auto value=frame(8,8,false);
  auto cal=std::make_shared<CameraCalibration>(*value.calibration);
  const uint64_t nan_bits=0x7ff8123456789abcULL;
  std::memcpy(&cal->depth.fx,&nan_bits,sizeof(nan_bits));
  cal->depth.p1=-0.0;value.calibration=cal;
  record_frame(*recorder, value);
  LT_CHECK(recorder->stop());
  const auto items=read_all(folder.path);
  LT_CHECK(items.size()==1);
  if(!items.empty())same_frame(value,items[0].frame);
  LT_CHECK(recorder->stats().frames_dropped>=1 && recorder->stats().imu_notifies_dropped==2);
}

LT_TEST(truncated_tail_recovers_committed_records_and_corruption_is_located) {
  Folder folder; auto recorder = make_recorder();
  LT_CHECK(recorder->start(folder.path.u8string(),"",""));
  const uint8_t bytes[] = {1,2,3};
  record_imu(*recorder, bytes,3,10);
  record_imu(*recorder, bytes,3,20);
  LT_CHECK(recorder->stop());
  const auto path = folder.path/"recording.ltrec";
  fs::resize_file(path, fs::file_size(path)-2);
  auto values = read_all(folder.path);
  LT_CHECK(values.size() == 1 && values[0].time_ns == 10);
  // Metadata is 16 + 8 bytes. First payload starts at 24 + 32.
  { std::fstream file(path,std::ios::binary|std::ios::in|std::ios::out);
    file.seekp(56); const char changed = 99; file.write(&changed,1); }
  auto opened = open_recording(folder.path.u8string());
  LT_CHECK(opened);
  RecordedItem untouched; untouched.time_ns = 999;
  auto failed = opened.value()->next(untouched);
  LT_CHECK(!failed && failed.error().find("byte 56") != std::string::npos);
  LT_CHECK(untouched.time_ns == 999);
}

LT_TEST(concurrent_producers_account_for_every_accepted_or_dropped_item) {
  Folder folder; auto recorder = make_recorder();
  LT_CHECK(recorder->start(folder.path.u8string(),"",""));
  constexpr int threads = 4, each = 80;
  std::vector<std::thread> workers;
  for (int thread = 0; thread < threads; ++thread) workers.emplace_back([&,thread] {
    for (int i = 0; i < each; ++i) {
      recorder->write_frame(frame(thread*each+i+1,thread*each+i,false));
      const uint8_t value = static_cast<uint8_t>(i);
      recorder->write_imu_notify(&value,1,thread*each+i);
    }
  });
  for (auto& worker : workers) worker.join();
  LT_CHECK(recorder->stop());
  const auto stats = recorder->stats();
  LT_CHECK(stats.frames_written+stats.frames_dropped == threads*each);
  LT_CHECK(stats.imu_notifies_written+stats.imu_notifies_dropped == threads*each);
  const auto items = read_all(folder.path);
  LT_CHECK(items.size() == stats.frames_written+stats.imu_notifies_written);
}

LT_TEST(synchronous_processing_matches_live_without_publishing_or_changing_live_calibration) {
  auto config = default_config().value();
  Engine live(config), replay(config);
  auto value = frame(77,123456,false);
  LT_CHECK(live.submit_frame(value));
  for (int i = 0; i < 300 && live.stats().frames_processed == 0; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  LT_CHECK(live.stats().frames_processed == 1);
  const auto actual = replay.process_frame(value);
  LT_CHECK(actual);
  if (actual) LT_CHECK(grid_digest(actual.value()) == grid_digest(live.latest_grid()));
  LT_CHECK(actual && actual.value().source_frame_id == 77 && actual.value().capture_time_ns == 123456);
  LT_CHECK(replay.latest_grid().status == GridStatus::kNoFrame && replay.stats().frames_processed == 0);
  LT_CHECK(!replay.intrinsics());
  value.calibration.reset();
  LT_CHECK(!replay.process_frame(value));
}

LT_TEST(debug_routes_record_raw_data_without_running_live_algorithms_then_resume) {
  Folder folder;
  Engine engine(default_config().value());
  ImuInput imu; DebugRecording debug;
  int samples = 0;
  LT_CHECK(debug.start_imu(imu, [&](const ImuSample&) { ++samples; }));
  const uint8_t packet[20] = {0x55, 0x61};
  debug.imu_notify(imu, packet, sizeof(packet), 100);
  LT_CHECK(samples == 1);
  LT_CHECK(engine.submit_frame(frame()));
  for(int i=0;i<300 && engine.stats().frames_processed==0;++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  LT_CHECK(engine.stats().frames_processed==1);
  LT_CHECK(debug.start(engine,folder.path.u8string(),"debug"));
  auto value = frame();
  const uint8_t bytes[] = {0x55,0x61,1};
  accepted(debug, true, [&] { LT_CHECK(debug.frame(engine,value)); });
  accepted(debug, false, [&] { debug.imu_notify(imu,bytes,3,150); });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  LT_CHECK(engine.stats().frames_processed == 1);
  LT_CHECK(engine.latest_grid().status == GridStatus::kNoFrame);
  LT_CHECK(debug.active() && debug.latest_imu(imu).find("录制") != std::string::npos);
  LT_CHECK(debug.stop(imu));
  auto items = read_all(folder.path);
  LT_CHECK(items.size() == 2);
  LT_CHECK(samples == 1);
  debug.imu_notify(imu, packet, sizeof(packet), 200);
  LT_CHECK(samples == 2); // The task-two callback survives raw recording stop.
  LT_CHECK(!debug.active() && debug.frame(engine,value));
  for (int i = 0; i < 300 && engine.stats().frames_processed == 1; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  LT_CHECK(engine.stats().frames_processed == 2);
}

LT_TEST_MAIN()
