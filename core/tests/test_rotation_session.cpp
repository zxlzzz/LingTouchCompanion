#include "../../apps/common/rotation_session.h"
#include "../../apps/common/imu_input.h"
#include "test_harness.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>

using namespace lingtouch;
namespace {
CameraRotationConfig defaults() { return CameraRotationConfig{}; }
constexpr int64_t T=1'000'000'000;
const uint8_t packet[20]={0x55,0x61,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x20};
ImuSample sample(int64_t t=T) { ImuSample s; s.time_ns=t; return s; }
std::string read_file(const std::string& name) {
  std::ifstream f(name); return std::string(std::istreambuf_iterator<char>(f),{});
}
size_t count(const std::string& s,const std::string& needle) {
  size_t n=0,p=0; while((p=s.find(needle,p))!=std::string::npos) {++n;p+=needle.size();} return n;
}
}
LT_TEST(imu_input_backward_compatibility_and_forwarding) {
  ImuInput input; LT_CHECK(input.start()); input.push(packet,20,T);
  LT_CHECK(!input.latest_text().empty()); input.stop(); LT_CHECK(input.latest_text().empty());
  RotationSession rotation; LT_CHECK(rotation.configure(defaults()));
  LT_CHECK(input.start([&](const ImuSample& s){rotation.push(s);}));
  input.push(packet,20,T); LT_CHECK(rotation.reference(T));
  LT_CHECK(rotation.snapshot(1,T,T,true).find("\"status\":\"ok\"")!=std::string::npos);
  input.stop();
}
LT_TEST(streaming_and_fresh_frame_required) {
  RotationSession s; LT_CHECK(s.configure(defaults())); s.push(sample()); LT_CHECK(s.reference(T));
  LT_CHECK(s.snapshot(1,T,T,false).find("no_recent_frame")!=std::string::npos);
  LT_CHECK(s.snapshot(0,T,T,true).find("no_recent_frame")!=std::string::npos);
  LT_CHECK(s.snapshot(1,T,T+500'000'001,true).find("no_recent_frame")!=std::string::npos);
  LT_CHECK(s.snapshot(1,T+1,T,true).find("no_recent_frame")!=std::string::npos);
  s.reset("test_disconnect");
  LT_CHECK(s.snapshot(1,T,T,true).find("no_imu")!=std::string::npos);
}
LT_TEST(log_records_configuration_reference_and_deduplicated_frames) {
  const std::string path="rotation_session_test.jsonl";
  RotationSession s; LT_CHECK(s.configure(defaults())); s.push(sample()); LT_CHECK(s.reference(T));
  LT_CHECK(s.start_log(path)); LT_CHECK(!s.start_log(path));
  LT_CHECK(!s.reference(T)); // 开始记录会清除参考/缓存，必须再归零
  s.push(sample()); LT_CHECK(s.reference(T));
  s.snapshot(1,T,T,true); s.snapshot(1,T,T+1,true);
  s.push(sample(T+10'000'000)); s.snapshot(2,T+10'000'000,T+10'000'000,true);
  LT_CHECK(s.stop_log()); LT_CHECK(!s.stop_log());
  const auto text=read_file(path);
  LT_CHECK(count(text,"\"type\":\"rotation\"")==2);
  LT_CHECK(count(text,"\"type\":\"imu\"")==2);
  LT_CHECK(text.find("\"camera_from_imu\":[1,0,0,0,1,0,0,0,1]")!=std::string::npos);
  LT_CHECK(text.find("\"type\":\"reference\"")!=std::string::npos);
  LT_CHECK(text.find("not_evaluated")!=std::string::npos);
  std::remove(path.c_str());
}
LT_TEST(log_open_failure_and_rejected_nonfinite_sample) {
  RotationSession s; LT_CHECK(!s.start_log("/nonexistent_lingtouch_dir/log.jsonl"));
  const std::string path="rotation_session_invalid.jsonl";
  LT_CHECK(s.start_log(path)); auto bad=sample(); bad.euler_deg[0]=std::numeric_limits<double>::quiet_NaN();
  s.push(bad); LT_CHECK(s.stop_log()); const auto text=read_file(path);
  LT_CHECK(text.find("\"accepted\":false")!=std::string::npos);
  LT_CHECK(text.find("\"euler_deg\":[null,0,0]")!=std::string::npos);
  std::remove(path.c_str());
}
LT_TEST(tilted_mount_levels_from_gravity_and_preserves_yaw) {
  RotationSession session;
  const auto config = default_config();
  LT_CHECK(config);
  LT_CHECK(!session.configure_text(format_config(config.value())));
  Config mounted = config.value();
  mounted.imu.axes_in_camera = std::array<int, 3>{{-1, -3, -2}};
  LT_CHECK(session.configure_text(format_config(mounted)));
  LT_CHECK(!session.level_reference(T));
  constexpr int64_t period = 100'000'000;
  auto imu = sample();
  const double tilt = -39.0 * std::acos(-1.0) / 180.0;
  imu.euler_deg = {{-39.0, 0.0, 0.0}};
  imu.accel_g = {{0.0, std::sin(tilt), std::cos(tilt)}};
  for (int i = 0; i < 5; ++i) {
    imu.time_ns = T + i * period;
    session.push(imu);
  }
  LT_CHECK(!session.level_reference(imu.time_ns + 2 * period));
  LT_CHECK(session.level_reference(imu.time_ns + 80'000'000));
  imu.time_ns += period;
  imu.euler_deg[2] = -30.0;
  session.push(imu);
  const auto result = session.snapshot(1, imu.time_ns, imu.time_ns, true);
  const auto angle = [&](const std::string& name) {
    const auto key = "\"" + name + "\":";
    const auto pos = result.find(key);
    LT_CHECK(pos != std::string::npos);
    return std::stod(result.substr(pos + key.size()));
  };
  LT_CHECK_NEAR(angle("yaw_right_deg"), 30.0, 1e-6);
  LT_CHECK_NEAR(angle("pitch_down_deg"), 0.0, 1e-6);
  LT_CHECK_NEAR(angle("roll_clockwise_deg"), 0.0, 1e-6);
}
LT_TEST(frame_diagnostics_distinguish_missing_future_and_stale_frames) {
  RotationSession s;
  LT_CHECK(s.configure(defaults()));
  LT_CHECK(s.snapshot(1,T,T,false).find("not_receiving") != std::string::npos);
  LT_CHECK(s.snapshot(0,T,T,true).find("missing_frame_id") != std::string::npos);
  LT_CHECK(s.snapshot(1,0,T,true).find("missing_capture_time") != std::string::npos);
  LT_CHECK(s.snapshot(1,T+1,T,true).find("capture_time_in_future") != std::string::npos);
  LT_CHECK(s.snapshot(1,T,T+500000001,true).find("frame_too_old") != std::string::npos);
  const std::string path = "rotation-diagnostic-test.jsonl";
  LT_CHECK(s.start_log(path));
  s.snapshot(1,T,T+600000000,true);
  s.snapshot(1,T,T+700000000,true);
  LT_CHECK(s.stop_log());
  LT_CHECK(count(read_file(path), "frame_diagnostic") == 1);
  std::remove(path.c_str());
}

LT_TEST_MAIN()
