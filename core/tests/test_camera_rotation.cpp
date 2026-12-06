#include "lingtouch/camera_rotation.h"
#include "test_harness.h"
#include <cmath>
#include <limits>
#include <thread>

using namespace lingtouch;
namespace {
CameraRotationConfig defaults() { return CameraRotationConfig{}; }
constexpr int64_t T=1'000'000'000, MS=1'000'000;
ImuSample pose(int64_t t,double r=0,double p=0,double y=0) {
  ImuSample s; s.time_ns=t; s.euler_deg={{r,p,y}}; return s;
}
auto ready() {
  auto e=make_camera_rotation_estimator(); LT_CHECK(e->configure(defaults()));
  LT_CHECK(e->push(pose(T))); LT_CHECK(e->set_reference(T)); return e;
}
void identity(const std::array<double,9>& r) {
  for(size_t i=0;i<9;++i) LT_CHECK_NEAR(r[i],i%4==0?1:0,1e-9);
}
}

LT_TEST(explicit_config_and_reference_required) {
  auto e=make_camera_rotation_estimator();
  LT_CHECK(e->estimate(1,T).code==CameraRotationCode::kNotConfigured);
  LT_CHECK(!e->set_reference(T)); LT_CHECK(e->configure(defaults()));
  LT_CHECK(e->estimate(1,T).code==CameraRotationCode::kNoImu);
  LT_CHECK(e->push(pose(T)));
  LT_CHECK(e->estimate(1,T).code==CameraRotationCode::kNoReference);
  LT_CHECK(e->set_reference(T)); identity(e->estimate(1,T).reference_from_camera);
}
LT_TEST(low_head_left_right_and_roll_signs) {
  auto e=ready();
  LT_CHECK(e->push(pose(T+10*MS,-30,0,0)));
  auto a=e->estimate(1,T+10*MS); LT_CHECK_NEAR(a.pitch_down_deg,30,1e-8);
  LT_CHECK(e->push(pose(T+20*MS,0,30,0)));
  a=e->estimate(2,T+20*MS); LT_CHECK_NEAR(a.yaw_right_deg,30,1e-8);
  LT_CHECK_NEAR(a.reference_from_camera[2],0.5,1e-9); // 前向 z 的 x 分量向右
  LT_CHECK(e->push(pose(T+30*MS,0,-30,0)));
  LT_CHECK_NEAR(e->estimate(3,T+30*MS).yaw_right_deg,-30,1e-8);
  LT_CHECK(e->push(pose(T+40*MS,0,0,25)));
  LT_CHECK_NEAR(e->estimate(4,T+40*MS).roll_clockwise_deg,25,1e-8);
}
LT_TEST(non_identity_mount_conjugates_rotation) {
  auto e=make_camera_rotation_estimator(); CameraRotationConfig c=defaults();
  c.camera_from_imu={{1,0,0,0,0,-1,0,1,0}}; // IMU +Z 对应相机 -Y
  LT_CHECK(e->configure(c)); LT_CHECK(e->push(pose(T))); LT_CHECK(e->set_reference(T));
  LT_CHECK(e->push(pose(T+10*MS,0,0,30)));
  LT_CHECK_NEAR(e->estimate(1,T+10*MS).yaw_right_deg,-30,1e-8);
}
LT_TEST(reference_removes_nonzero_initial_attitude) {
  auto e=ready(); LT_CHECK(e->push(pose(T+10*MS,20,30,40)));
  LT_CHECK(e->set_reference(T+10*MS));
  identity(e->estimate(2,T+10*MS).reference_from_camera);
}
LT_TEST(combined_rotations_order_and_matrix_direction) {
  auto e=ready();
  ImuSample s=pose(T+10*MS); s.has_quat=true;
  // 先绕当前 z 90°，再绕参考 y 90°：Ry(90)*Rz(90)，wxyz=(.5,.5,.5,.5)
  s.quat={{.5,.5,.5,.5}}; LT_CHECK(e->push(s));
  auto a=e->estimate(1,s.time_ns);
  const std::array<double,9> expected{{0,0,1,1,0,0,0,1,0}};
  for(size_t i=0;i<9;++i) LT_CHECK_NEAR(a.reference_from_camera[i],expected[i],1e-8);
  LT_CHECK_NEAR(a.yaw_right_deg,90,1e-8); LT_CHECK_NEAR(a.roll_clockwise_deg,90,1e-8);
}
LT_TEST(shortest_arc_across_180_degrees) {
  auto e=ready();
  LT_CHECK(e->push(pose(T+20*MS,0,0,179)));
  LT_CHECK(e->set_reference(T+20*MS));
  LT_CHECK(e->push(pose(T+40*MS,0,0,-179)));
  auto a=e->estimate(7,T+30*MS);
  LT_CHECK(a.interpolated); LT_CHECK_NEAR(a.roll_clockwise_deg,1,1e-8);
  LT_CHECK(a.imu_before_ns==T+20*MS && a.imu_after_ns==T+40*MS);
  LT_CHECK(a.nearest_delta_ns==-10*MS);
  LT_CHECK_NEAR(e->estimate(8,T+40*MS).roll_clockwise_deg,2,1e-8);
}
LT_TEST(quaternion_normalization_and_double_cover) {
  auto e=ready(); ImuSample s=pose(T+20*MS); s.has_quat=true;
  s.quat={{2,0,0,2}}; LT_CHECK(e->push(s));
  s.time_ns+=20*MS; s.quat={{-2,0,0,-2}}; LT_CHECK(e->push(s));
  LT_CHECK_NEAR(e->estimate(1,T+30*MS).roll_clockwise_deg,90,1e-8);
}
LT_TEST(nearest_time_limits_and_gaps) {
  auto e=ready();
  LT_CHECK(e->estimate(1,T+50*MS).code==CameraRotationCode::kOk);
  LT_CHECK(e->estimate(1,T+50*MS+1).code==CameraRotationCode::kTimeMismatch);
  LT_CHECK(e->estimate(1,T-50*MS).code==CameraRotationCode::kOk);
  LT_CHECK(e->estimate(1,T-50*MS-1).code==CameraRotationCode::kTimeMismatch);
  LT_CHECK(e->push(pose(T+200*MS,0,0,80)));
  auto early = e->estimate(2,T+MS);
  LT_CHECK(early.code==CameraRotationCode::kOk && !early.interpolated);
  LT_CHECK_NEAR(early.roll_clockwise_deg,0,1e-8);
  auto late = e->estimate(3,T+150*MS);
  LT_CHECK(late.code==CameraRotationCode::kOk && !late.interpolated);
  LT_CHECK_NEAR(late.roll_clockwise_deg,80,1e-8);
  LT_CHECK(e->estimate(4,T+100*MS).code==CameraRotationCode::kTimeMismatch);
  LT_CHECK(e->estimate(2,0).code==CameraRotationCode::kInvalidTime);
}
LT_TEST(bounded_buffer_duplicate_and_out_of_order) {
  auto e=make_camera_rotation_estimator(); CameraRotationConfig c=defaults(); c.capacity=2;
  LT_CHECK(e->configure(c)); LT_CHECK(e->push(pose(T))); LT_CHECK(e->set_reference(T));
  LT_CHECK(e->push(pose(T+100*MS,0,0,10)));
  LT_CHECK(e->push(pose(T+100*MS,0,0,20)));
  LT_CHECK_NEAR(e->estimate(1,T+100*MS).roll_clockwise_deg,20,1e-8);
  LT_CHECK(!e->push(pose(T+90*MS)));
  LT_CHECK(e->push(pose(T+200*MS)));
  LT_CHECK(e->estimate(1,T).code==CameraRotationCode::kTimeMismatch);
}
LT_TEST(invalid_data_is_rejected_without_poisoning_state) {
  auto e=ready(); auto s=pose(T+MS);
  s.euler_deg[0]=std::numeric_limits<double>::quiet_NaN(); LT_CHECK(!e->push(s));
  s.has_quat=true; s.quat={{0,0,0,0}}; LT_CHECK(!e->push(s));
  s.quat={{std::numeric_limits<double>::infinity(),0,0,0}}; LT_CHECK(!e->push(s));
  LT_CHECK(!e->push(pose(-1))); identity(e->estimate(1,T).reference_from_camera);
}
LT_TEST(invalid_configuration_preserves_old_state) {
  auto e=ready(); CameraRotationConfig c=defaults(); c.camera_from_imu[0]=-1;
  LT_CHECK(!e->configure(c)); // 镜像不是旋转
  c.camera_from_imu[0]=2; LT_CHECK(!e->configure(c));
  c=defaults(); c.capacity=1; LT_CHECK(!e->configure(c));
  c=defaults(); c.max_nearest_ns=0; LT_CHECK(!e->configure(c));
  identity(e->estimate(1,T).reference_from_camera);
}
LT_TEST(reset_and_reconfigure_clear_old_session) {
  auto e=ready(); e->reset(); LT_CHECK(e->estimate(1,T).code==CameraRotationCode::kNoImu);
  LT_CHECK(e->push(pose(T+MS))); LT_CHECK(e->estimate(1,T+MS).code==CameraRotationCode::kNoReference);
  LT_CHECK(e->set_reference(T+MS)); LT_CHECK(e->configure(defaults()));
  LT_CHECK(e->estimate(1,T+MS).code==CameraRotationCode::kNoImu);
}
LT_TEST(stale_reference_request_does_not_replace_reference) {
  auto e=ready(); LT_CHECK(!e->set_reference(T+100*MS));
  identity(e->estimate(1,T).reference_from_camera);
}
LT_TEST(gimbal_lock_keeps_matrix_but_hides_euler) {
  auto e=ready(); LT_CHECK(e->push(pose(T+MS,-90)));
  auto a=e->estimate(1,T+MS); LT_CHECK(a.code==CameraRotationCode::kOk);
  LT_CHECK(!a.euler_valid); LT_CHECK_NEAR(a.reference_from_camera[5],1,1e-8);
  LT_CHECK(camera_rotation_json(a).find("\"angles\":null")!=std::string::npos);
}
LT_TEST(failed_estimate_is_not_serialized_as_zero_rotation) {
  auto e=ready(); auto s=camera_rotation_json(e->estimate(1,T+100*MS));
  LT_CHECK(s.find("\"rotation\":null")!=std::string::npos);
  LT_CHECK(s.find("time_mismatch")!=std::string::npos);
}
LT_TEST(concurrent_push_and_estimate) {
  auto e=ready();
  std::thread producer([&] { for(int i=1;i<=2000;++i) e->push(pose(T+i*MS,0,0,i%90)); });
  for(int i=1;i<=2000;++i) {
    auto a=e->estimate(i,T+i*MS);
    LT_CHECK(a.code==CameraRotationCode::kOk || a.code==CameraRotationCode::kTimeMismatch);
  }
  producer.join();
  LT_CHECK(e->estimate(2000,T+2000*MS).code==CameraRotationCode::kOk);
}
LT_TEST(ble_parser_to_rotation_end_to_end) {
  auto e=ready(); auto imu=make_wit_ble_imu_adapter();
  LT_CHECK(imu->start([&](const ImuSample& s) { LT_CHECK(e->push(s)); }));
  uint8_t packet[20]{}; packet[0]=0x55; packet[1]=0x61;
  packet[19]=0x20; // yaw 0x2000 = 45°；同轴安装时是相机 roll
  imu->push_notify(packet,7,T+MS); imu->push_notify(packet+7,13,T+2*MS);
  LT_CHECK_NEAR(e->estimate(1,T+2*MS).roll_clockwise_deg,45,1e-8);
  imu->stop();
}
LT_TEST(quaternion_takes_precedence_over_euler) {
  auto e=ready(); auto s=pose(T+MS); s.has_quat=true;
  s.euler_deg[0]=std::numeric_limits<double>::quiet_NaN();
  LT_CHECK(e->push(s)); identity(e->estimate(1,T+MS).reference_from_camera);
}
LT_TEST(interpolation_exact_half_of_90_degrees) {
  auto e=ready(); LT_CHECK(e->push(pose(T+100*MS,0,90,0)));
  auto a=e->estimate(99,T+50*MS); LT_CHECK_NEAR(a.yaw_right_deg,45,1e-8);
  LT_CHECK(a.frame_id==99 && a.capture_time_ns==T+50*MS && a.reference_time_ns==T);
}
LT_TEST(non_identity_reference_composition) {
  auto e=ready(); auto s=pose(T+MS); s.has_quat=true;
  const double h=std::sqrt(.5); s.quat={{h,0,0,h}};
  LT_CHECK(e->push(s)); LT_CHECK(e->set_reference(s.time_ns));
  // q_current = q_reference * q_x90
  s.time_ns+=MS; s.quat={{.5,.5,.5,.5}}; LT_CHECK(e->push(s));
  auto a=e->estimate(1,s.time_ns);
  LT_CHECK_NEAR(a.reference_from_camera[5],-1,1e-8);
  LT_CHECK_NEAR(a.reference_from_camera[7],1,1e-8);
}
LT_TEST_MAIN()
