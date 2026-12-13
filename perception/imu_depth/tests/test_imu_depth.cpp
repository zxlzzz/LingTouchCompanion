#include "lingtouch/perception/imu_depth.h"
#include "test_harness.h"
#include "../../../apps/common/debug_recording.h"
#include "lingtouch/report_json.h"
#include <chrono>
#include <thread>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace lingtouch;
using namespace lingtouch::imu_depth;
namespace {
constexpr int64_t kTime = 1000000000;
constexpr double kPi = 3.14159265358979323846;

Config simulation_config() {
  const auto defaults = default_config();
  const auto parsed = parse_config("imu.axes_in_camera = +z,-x,-y\n", defaults.value(), false);
  return parsed.value();
}

std::unique_ptr<Processor> processor(Settings settings = {}) {
  auto made = Processor::create(simulation_config(), settings);
  LT_CHECK(made);
  return std::move(made.value());
}

ImuSample attitude(double pitch = 0, double roll = 0, double yaw = 0, int64_t time_ns = kTime) {
  ImuSample out;
  out.time_ns = time_ns;
  out.euler_deg = {roll, pitch, yaw};
  return out;
}

FrameBundle frame(uint16_t depth = 2250) {
  auto calibration = std::make_shared<CameraCalibration>();
  calibration->depth.width = 128;
  calibration->depth.height = 96;
  calibration->depth.fx = calibration->depth.fy = 100;
  calibration->depth.cx = 63.5;
  calibration->depth.cy = 47.5;
  FrameBundle out;
  out.calibration = calibration;
  out.depth.width = 128;
  out.depth.height = 96;
  out.depth.depth_mm.assign(128 * 96, depth);
  out.depth.frame_id = 42;
  out.depth.capture_time_ns = kTime;
  return out;
}

FrameBundle wall_seen_with_pitch(double pitch_deg) {
  auto out = frame();
  const double angle = pitch_deg * kPi / 180;
  for (int y = 0; y < 96; ++y) {
    const double denominator = std::cos(angle) - std::sin(angle) * (y - 47.5) / 100;
    const uint16_t depth = static_cast<uint16_t>(std::lround(2250 / denominator));
    for (int x = 0; x < 128; ++x) out.depth.depth_mm[y * 128 + x] = depth;
  }
  return out;
}

void check_wall_row(const SpatialGrid& grid) {
  LT_CHECK(grid.ready());
  LT_CHECK(grid.bits[cell_index(2, 4)] == 1);
  for (int row = 0; row < kGridRows; ++row) {
    if (row == 2) continue;
    for (int col = 0; col < kGridCols; ++col) LT_CHECK(grid.obstacle_subblocks[cell_index(row, col)] == 0);
  }
}

std::array<uint8_t, 20> packet(double pitch = 0) {
  std::array<uint8_t, 20> bytes{};
  bytes[0] = 0x55;
  bytes[1] = 0x61;
  bytes[7] = 8;  // Az = 2048 / 32768 * 16 = 1 g.
  const int value = static_cast<int>(std::lround(pitch / 180 * 32768));
  bytes[16] = static_cast<uint8_t>(value & 255);
  bytes[17] = static_cast<uint8_t>((value >> 8) & 255);
  return bytes;
}
}  // namespace

LT_TEST(wall_without_any_floor_produces_obstacles) {
  auto engine = processor();
  LT_CHECK(engine->push_imu_sample(attitude()));
  check_wall_row(engine->process(frame()));
}

LT_TEST(pitch_up_and_down_keep_the_same_horizontal_distance) {
  for (double pitch : {-30.0, -15.0, 15.0, 30.0}) {
    auto engine = processor();
    engine->push_imu_sample(attitude(pitch));
    check_wall_row(engine->process(wall_seen_with_pitch(pitch)));
  }
}

LT_TEST(roll_and_yaw_do_not_shift_a_frontal_wall_into_other_distance_rows) {
  for (double roll : {-30.0, 30.0}) {
    auto engine = processor();
    engine->push_imu_sample(attitude(0, roll, 120));
    check_wall_row(engine->process(frame()));
  }
}

LT_TEST(a_different_mount_mapping_with_matching_imu_pose_produces_the_same_grid) {
  const auto config = parse_config("imu.axes_in_camera = +x,+y,+z\n", simulation_config(), false);
  auto made = Processor::create(config.value(), {});
  LT_CHECK(made);
  auto changed = std::move(made.value());
  changed->push_imu_sample(attitude(0, -90, -90));
  const auto grid = changed->process(frame());
  auto baseline = processor();
  baseline->push_imu_sample(attitude());
  LT_CHECK(grid.obstacle_subblocks == baseline->process(frame()).obstacle_subblocks);
}

LT_TEST(bracketing_samples_are_interpolated_before_projection) {
  auto engine = processor();
  engine->push_imu_sample(attitude(30, 0, -179, kTime + 20000000));
  engine->push_imu_sample(attitude(-30, 0, 179, kTime - 20000000));
  const auto grid = engine->process(frame());
  LT_CHECK(grid.imu_interpolated);
  check_wall_row(grid);
}

LT_TEST(raw_default_ble_packets_and_every_fragment_split_use_the_existing_decoder) {
  const auto bytes = packet();
  for (size_t split = 0; split <= bytes.size(); ++split) {
    auto engine = processor();
    engine->push_imu_notify(bytes.data(), split, kTime - 1000000);
    engine->push_imu_notify(bytes.data() + split, bytes.size() - split, kTime);
    check_wall_row(engine->process(frame()));
  }
}

LT_TEST(a_thin_post_counts_as_one_subblock_at_every_K) {
  auto input = frame(4000);
  for (int y = 20; y < 76; ++y)
    for (int x = 66; x < 68; ++x) input.depth.depth_mm[y * 128 + x] = 2250;
  auto engine = processor();
  engine->push_imu_sample(attitude());
  auto grid = engine->process(input);
  const int cell = cell_index(2, 4);
  LT_CHECK(grid.obstacle_subblocks[cell] == 1);
  for (int k = 1; k <= 16; ++k) {
    LT_CHECK(apply_k(grid, k));
    LT_CHECK(grid.bits[cell] == (k == 1 ? 1 : 0));
  }
  const auto previous = grid.bits;
  LT_CHECK(!apply_k(grid, 0));
  LT_CHECK(grid.bits == previous);
}

LT_TEST(a_small_supported_obstacle_is_preserved_and_an_isolated_pixel_is_filtered) {
  auto input = frame(4000);
  for (int y = 68; y < 70; ++y)
    for (int x = 66; x < 68; ++x) input.depth.depth_mm[y * 128 + x] = 2250;
  input.depth.depth_mm[80 * 128 + 30] = 2250;
  auto engine = processor();
  engine->push_imu_sample(attitude());
  const auto grid = engine->process(input);
  LT_CHECK(grid.obstacle_subblocks[cell_index(2, 4)] == 1);
  LT_CHECK(grid.occupied_voxels == 1);
}

LT_TEST(floor_and_five_centimeter_floor_noise_do_not_become_obstacles) {
  auto input = frame(0);
  for (int y = 48; y < 96; ++y) {
    for (int x = 0; x < 128; ++x) {
      const double height_noise = x % 2 ? 0.05 : -0.05;
      const double depth = (1.7 - height_noise) * 1000 / ((y - 47.5) / 100);
      if (depth <= 5000) input.depth.depth_mm[y * 128 + x] = static_cast<uint16_t>(std::lround(depth));
    }
  }
  auto engine = processor();
  engine->push_imu_sample(attitude());
  const auto grid = engine->process(input);
  LT_CHECK(grid.ready());
  LT_CHECK(grid.occupied_voxels == 0);
}

LT_TEST(overhead_obstacles_are_included_and_height_reference_is_adjustable) {
  auto input = frame(4000);
  for (int y = 19; y < 29; ++y)
    for (int x = 50; x < 78; ++x) input.depth.depth_mm[y * 128 + x] = 2250;
  auto engine = processor();
  engine->push_imu_sample(attitude());
  const auto grid = engine->process(input);
  LT_CHECK(grid.bits[cell_index(2, 4)] == 1);
  Settings low_band;
  low_band.max_height_m = 1.9;
  auto lower = processor(low_band);
  lower->push_imu_sample(attitude());
  LT_CHECK(lower->process(input).occupied_voxels == 0);
  Settings lower_camera;
  lower_camera.camera_height_m = 1.0;
  lower_camera.max_height_m = 1.9;
  auto changed = processor(lower_camera);
  changed->push_imu_sample(attitude());
  LT_CHECK(changed->process(input).bits[cell_index(2, 4)] == 1);
}

LT_TEST(ray_evidence_marks_free_space_and_preserves_occluded_space_as_unknown) {
  Settings settings;
  settings.min_height_m = 1.6;
  settings.max_height_m = 1.8;
  auto engine = processor(settings);
  engine->push_imu_sample(attitude());
  const auto far = engine->process(frame(4000));
  LT_CHECK(far.states[cell_index(5, 4)] == CellState::kFree);
  const auto wall = engine->process(frame(2250));
  LT_CHECK(wall.states[cell_index(0, 4)] == CellState::kUnknown);
  const auto empty = engine->process(frame(0));
  LT_CHECK(std::all_of(empty.states.begin(), empty.states.end(), [](CellState s) { return s == CellState::kUnknown; }));
}

LT_TEST(reflection_suspect_is_unknown_instead_of_an_obstacle_or_free_space) {
  auto input = frame(0);
  for (int y = 35; y < 55; ++y)
    for (int x = 50; x < 75; ++x) input.depth.depth_mm[y * 128 + x] = 1200;
  auto engine = processor();
  engine->push_imu_sample(attitude());
  const auto grid = engine->process(input);
  LT_CHECK(grid.reflection_suspect_pixels > 0);
  LT_CHECK(grid.occupied_voxels == 0);
  LT_CHECK(std::all_of(grid.states.begin(), grid.states.end(), [](CellState s) { return s == CellState::kUnknown; }));
}

LT_TEST(a_near_surface_cropped_by_the_image_is_not_an_isolated_reflection_island) {
  auto input = frame(0);
  for (int y = 20; y < 96; ++y)
    for (int x = 55; x < 128; ++x) input.depth.depth_mm[y * 128 + x] = 1200;
  auto engine = processor();
  engine->push_imu_sample(attitude());
  const auto grid = engine->process(input);
  LT_CHECK(grid.reflection_suspect_pixels == 0);
  LT_CHECK(grid.occupied_voxels > 0);
}

LT_TEST(missing_stale_and_reset_imu_never_export_an_all_clear_matrix) {
  auto engine = processor();
  auto missing = engine->process(frame());
  LT_CHECK(missing.status == FrameStatus::kMissingImu);
  LT_CHECK(to_json(missing).find("\"matrix\":null") != std::string::npos);
  LT_CHECK(!apply_k(missing, 3));
  engine->push_imu_sample(attitude(0, 0, 0, kTime - 101000000));
  LT_CHECK(engine->process(frame()).status == FrameStatus::kStaleImu);
  engine->push_imu_sample(attitude());
  LT_CHECK(engine->process(frame()).ready());
  engine->reset();
  LT_CHECK(engine->process(frame()).status == FrameStatus::kMissingImu);
}

LT_TEST(invalid_mount_calibration_frame_and_angles_are_rejected) {
  LT_CHECK(!Processor::create(default_config().value(), {}));
  auto config = simulation_config();
  config.imu.axes_in_camera = std::array<int, 3>{1, 1, 3};
  LT_CHECK(!Processor::create(config, {}));
  auto engine = processor();
  auto sample = attitude();
  sample.euler_deg[0] = std::numeric_limits<double>::quiet_NaN();
  LT_CHECK(!engine->push_imu_sample(sample));
  engine->push_imu_sample(attitude());
  auto input = frame();
  input.depth.depth_mm.pop_back();
  LT_CHECK(!engine->process(input).ready());
  input = frame();
  auto calibration = std::make_shared<CameraCalibration>(*input.calibration);
  calibration->depth.fx = 0;
  input.calibration = calibration;
  LT_CHECK(!engine->process(input).ready());
}

LT_TEST(radial_depth_uses_the_per_frame_depth_meaning) {
  auto input = frame();
  auto calibration = std::make_shared<CameraCalibration>(*input.calibration);
  calibration->depth_meaning = DepthMeaning::kRadialDistance;
  input.calibration = calibration;
  for (int y = 0; y < 96; ++y) {
    for (int x = 0; x < 128; ++x) {
      const double xn = (x - 63.5) / 100, yn = (y - 47.5) / 100;
      input.depth.depth_mm[y * 128 + x] = static_cast<uint16_t>(std::lround(2250 * std::sqrt(1 + xn * xn + yn * yn)));
    }
  }
  auto engine = processor();
  engine->push_imu_sample(attitude());
  check_wall_row(engine->process(input));
}

LT_TEST(a_vertical_optical_axis_uses_a_finite_horizontal_reference) {
  auto engine = processor();
  engine->push_imu_sample(attitude(90));
  const auto grid = engine->process(frame());
  LT_CHECK(grid.ready());
  LT_CHECK(grid.heading_from_camera_right);
  LT_CHECK(grid.occupied_voxels == 0);  // All endpoints are below the configured reference floor.
}

LT_TEST(calibrated_pose_tracks_pitch_and_rejects_wrong_frame_or_bad_matrix) {
  auto made = Processor::create_aligned(default_config().value(), {});
  LT_CHECK(made);
  auto input = wall_seen_with_pitch(30);
  CameraRotationEstimate rotation;
  rotation.code = CameraRotationCode::kOk;
  rotation.capture_time_ns = input.depth.capture_time_ns;
  rotation.frame_id = input.depth.frame_id;
  const double c = std::cos(kPi/6), s = std::sin(kPi/6);
  rotation.reference_from_camera = {{1,0,0, 0,c,s, 0,-s,c}};
  OccupancyGrid travel;
  HeightGrid height;
  const auto run = [&] {
    return made.value()->process_aligned(input.depth, input.calibration->depth,
                                         DepthMeaning::kOpticalAxisZ, rotation, &travel, &height);
  };
  check_wall_row(run());
  LT_CHECK(travel.imu_depth && travel.status == GridStatus::kOk && height.status == GridStatus::kOk);
  LT_CHECK(std::abs(travel.ground.pitch_deg - 30) < 1e-6);
  LT_CHECK(travel.source_frame_id == height.source_frame_id);
  ++rotation.frame_id;
  LT_CHECK(!run().ready() && travel.status == GridStatus::kPoseUnavailable);
  --rotation.frame_id;
  ++rotation.capture_time_ns;
  LT_CHECK(!run().ready() && height.status == GridStatus::kPoseUnavailable);
  --rotation.capture_time_ns;
  rotation.reference_from_camera[0] = -1;
  LT_CHECK(!run().ready());
  rotation.reference_from_camera[0] = std::numeric_limits<double>::quiet_NaN();
  LT_CHECK(!run().ready());
}

LT_TEST(mobile_route_explicit_selection_no_reference_stale_disconnect_and_restore) {
  const auto config = default_config().value();
  Engine engine(config);
  RotationSession rotation;
  DebugRecording route;
  ImuInput imu;
  auto input = frame(1750);
  HeightGrid height;
  const auto publish = [&] {
    ++input.depth.frame_id;
    LT_CHECK(route.frame(engine, input, &rotation));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (engine.latest_grid().source_frame_id != input.depth.frame_id &&
           std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto travel = engine.latest_grid(&height);
    LT_CHECK(travel.source_frame_id == input.depth.frame_id);
    LT_CHECK(height.source_frame_id == travel.source_frame_id);
    return travel;
  };
  LT_CHECK(!publish().imu_depth);
  LT_CHECK(!route.configure_imu_depth(engine, rotation, "", 1.7));
  LT_CHECK(!route.configure_imu_depth(engine, rotation, "+x,+x,+x", 1.7));
  LT_CHECK(!route.configure_imu_depth(engine, rotation, "+z,-x,-y", -1));
  LT_CHECK(route.configure_imu_depth(engine, rotation, "+z,-x,-y", 1.7));
  LT_CHECK(engine.latest_grid().status == GridStatus::kNoFrame);
  LT_CHECK(route.start_imu(imu, [&](const ImuSample& sample) { rotation.push(sample); }));
  const auto sample = packet();
  for (int i = 4; i >= 0; --i)
    route.imu_notify(imu, sample.data(), sample.size(), kTime - i * 10000000);
  const auto missing = publish();
  LT_CHECK(missing.status == GridStatus::kPoseUnavailable && missing.imu_depth);
  LT_CHECK(missing.ground.failure == "no_reference");
  LT_CHECK(!engine.encode_travel(missing, UnknownCellPolicy::kFlat));
  LT_CHECK(rotation.level_reference(kTime));
  const auto ready = publish();
  LT_CHECK(ready.status == GridStatus::kOk && ready.imu_depth);
  LT_CHECK(grid_json(ready, kTime).find("\"imu_depth\":true") != std::string::npos);
  LT_CHECK(ready.cells[cell_index(4, 4)] == CellState::kOccupied);
  LT_CHECK(engine.encode_travel(ready, UnknownCellPolicy::kFlat));
  LT_CHECK(height.status == GridStatus::kOk);
  LT_CHECK(std::count(height.cells.begin(), height.cells.end(), CellState::kOccupied) > 0);
  input.depth.capture_time_ns += 300000000;
  const auto stale = publish();
  LT_CHECK(stale.status == GridStatus::kPoseUnavailable);
  LT_CHECK(height.status == GridStatus::kPoseUnavailable);
  LT_CHECK(std::count(stale.cells.begin(), stale.cells.end(), CellState::kUnknown) == kGridCells);
  LT_CHECK(!engine.encode_legacy(stale, UnknownCellPolicy::kFlat));
  route.stop_imu(imu);
  rotation.reset("imu_stop");
  route.reset_imu_grid(engine);
  LT_CHECK(engine.latest_grid().status == GridStatus::kNoFrame);
  LT_CHECK(publish().status == GridStatus::kPoseUnavailable);
  LT_CHECK(route.configure_imu_depth(engine, rotation, "", 0));
  LT_CHECK(!publish().imu_depth);
}

LT_TEST_MAIN()
