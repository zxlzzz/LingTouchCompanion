#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "lingtouch/camera_rotation.h"

namespace lingtouch::imu_depth {

constexpr int kFineCols = kGridCols * kSubblocksPerSide;
constexpr int kFineRows = kGridRows * kSubblocksPerSide;
constexpr int kFineCells = kFineCols * kFineRows;

struct Settings {
  double camera_height_m = 1.7;
  double min_height_m = 0.15;
  double max_height_m = 2.4;
  int k = 3;
  int min_voxel_points = 4;
  int max_imu_skew_ms = 100;
};

enum class FrameStatus { kOk, kInvalidInput, kMissingImu, kStaleImu };

struct SpatialGrid {
  FrameStatus status = FrameStatus::kInvalidInput;
  std::string message;
  uint64_t frame_id = 0;
  int64_t capture_time_ns = 0;
  int k = 3;
  double camera_height_m = 0;
  double imu_skew_ms = 0;
  bool imu_interpolated = false;
  bool relative_pose = false;
  bool heading_from_camera_right = false;
  std::array<CellState, kGridCells> states{};
  std::array<uint8_t, kGridCells> bits{};
  std::array<uint8_t, kGridCells> obstacle_subblocks{};
  std::array<uint8_t, kGridCells> free_subblocks{};
  // Same row order as the 9x6 grid: far to near, left to right.
  std::array<uint8_t, kFineCells> fine_obstacles{};
  uint32_t valid_pixels = 0;
  uint32_t filtered_pixels = 0;
  uint32_t reflection_suspect_pixels = 0;
  uint32_t points_in_height_band = 0;
  uint32_t occupied_voxels = 0;
  SpatialGrid() { states.fill(CellState::kUnknown); }
  bool ready() const { return status == FrameStatus::kOk; }
};

// Changes K using the completed frame's counts, without repeating depth work.
Status apply_k(SpatialGrid& grid, int k);
std::string to_json(const SpatialGrid& grid);

class Processor {
 public:
  // imu.axes_in_camera must be explicitly set. No ground-fit fallback.
  static Result<std::unique_ptr<Processor>> create(const Config& config, const Settings& settings);
  // Use an already calibrated camera pose. No raw IMU decoder or mount is needed.
  static Result<std::unique_ptr<Processor>> create_aligned(const Config& config, const Settings& settings);
  ~Processor();
  Processor(const Processor&) = delete;
  Processor& operator=(const Processor&) = delete;

  // Use either entry point: existing ImuAdapter output, or raw FFE4 notifications.
  // Both are thread-safe relative to process(). Raw bytes use the team's decoder.
  Status push_imu_sample(const ImuSample& sample);
  void push_imu_notify(const uint8_t* bytes, size_t size, int64_t received_ns);

  // Single depth consumer. bundle.color is optional and is not read.
  SpatialGrid process(const FrameBundle& bundle);
  // Uses only the supplied frame's rotation, referenced to a level, forward-facing camera.
  SpatialGrid process_aligned(const DepthFrame& depth, const CameraIntrinsics& intrinsics, DepthMeaning meaning,
                              const CameraRotationEstimate& pose, OccupancyGrid* travel = nullptr,
                              HeightGrid* height = nullptr);
  // Serialize reset with process and notification delivery on session changes.
  void reset();

 private:
  SpatialGrid project(const DepthFrame& depth, const CameraIntrinsics& intrinsics, DepthMeaning meaning,
                      const std::array<std::array<double, 3>, 3>& world, OccupancyGrid* travel, HeightGrid* height);
  struct State;
  explicit Processor(std::unique_ptr<State> state);
  std::unique_ptr<State> state_;
};

}  // namespace lingtouch::imu_depth
