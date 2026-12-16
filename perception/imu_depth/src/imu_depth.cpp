#include "lingtouch/perception/imu_depth.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <iomanip>
#include <limits>
#include <locale>
#include <iterator>
#include <mutex>
#include <sstream>
#include <utility>
#include <vector>

#include "lingtouch/perception/depth_geometry.h"

namespace lingtouch::imu_depth {
namespace {
using Vector = std::array<double, 3>;
using Matrix = std::array<Vector, 3>;  // Rows.
constexpr double kPi = 3.14159265358979323846;
constexpr double kVoxelM = kSubblockSizeM;
constexpr size_t kMaxImuSamples = 512;

double dot(const Vector& a, const Vector& b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Vector rotate(const Matrix& matrix, const Vector& point) {
  return {dot(matrix[0], point), dot(matrix[1], point), dot(matrix[2], point)};
}

struct Quaternion {
  double w = 1, x = 0, y = 0, z = 0;
};

Quaternion from_euler(const std::array<double, 3>& degrees) {
  const double roll = degrees[0] * kPi / 360;
  const double pitch = degrees[1] * kPi / 360;
  const double yaw = degrees[2] * kPi / 360;
  const double cr = std::cos(roll), sr = std::sin(roll);
  const double cp = std::cos(pitch), sp = std::sin(pitch);
  const double cy = std::cos(yaw), sy = std::sin(yaw);
  // Active IMU-to-world rotation, Rz(yaw) * Ry(pitch) * Rx(roll).
  return {cr * cp * cy + sr * sp * sy, sr * cp * cy - cr * sp * sy,
          cr * sp * cy + sr * cp * sy, cr * cp * sy - sr * sp * cy};
}

Quaternion interpolate(Quaternion a, Quaternion b, double fraction) {
  double cosine = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
  if (cosine < 0) {
    b = {-b.w, -b.x, -b.y, -b.z};
    cosine = -cosine;
  }
  double first = 1 - fraction, second = fraction;
  if (cosine < 0.9995) {
    const double angle = std::acos(std::clamp(cosine, -1.0, 1.0));
    first = std::sin((1 - fraction) * angle) / std::sin(angle);
    second = std::sin(fraction * angle) / std::sin(angle);
  }
  Quaternion out{first * a.w + second * b.w, first * a.x + second * b.x,
                 first * a.y + second * b.y, first * a.z + second * b.z};
  const double length = std::sqrt(out.w * out.w + out.x * out.x + out.y * out.y + out.z * out.z);
  out.w /= length;
  out.x /= length;
  out.y /= length;
  out.z /= length;
  return out;
}

Matrix as_matrix(const Quaternion& q) {
  return {{{1 - 2 * (q.y * q.y + q.z * q.z), 2 * (q.x * q.y - q.w * q.z), 2 * (q.x * q.z + q.w * q.y)},
           {2 * (q.x * q.y + q.w * q.z), 1 - 2 * (q.x * q.x + q.z * q.z), 2 * (q.y * q.z - q.w * q.x)},
           {2 * (q.x * q.z - q.w * q.y), 2 * (q.y * q.z + q.w * q.x), 1 - 2 * (q.x * q.x + q.y * q.y)}}};
}

struct TimedAttitude {
  int64_t time_ns;
  Quaternion rotation;
};

struct MatchedAttitude {
  Quaternion rotation;
  double skew_ms = 0;
  bool interpolated = false;
};

class AttitudeBuffer {
 public:
  Status push(const ImuSample& sample) {
    if (sample.time_ns <= 0) return Status::failure("IMU timestamp must be positive");
    for (double angle : sample.euler_deg) {
      if (!std::isfinite(angle) || std::abs(angle) > 180.01)
        return Status::failure("IMU Euler angles must be finite degrees in [-180, 180]");
    }
    const TimedAttitude value{sample.time_ns, from_euler(sample.euler_deg)};
    std::lock_guard<std::mutex> lock(mutex_);
    auto where = std::lower_bound(samples_.begin(), samples_.end(), sample.time_ns,
                                 [](const TimedAttitude& item, int64_t time) { return item.time_ns < time; });
    if (where != samples_.end() && where->time_ns == sample.time_ns) {
      *where = value;
    } else {
      samples_.insert(where, value);
    }
    while (samples_.size() > kMaxImuSamples) samples_.pop_front();
    return Status::success();
  }

  Result<MatchedAttitude> match(int64_t time_ns, int max_skew_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (samples_.empty()) return Result<MatchedAttitude>::failure("missing IMU sample");
    const auto after = std::lower_bound(samples_.begin(), samples_.end(), time_ns,
                                       [](const TimedAttitude& item, int64_t time) { return item.time_ns < time; });
    const auto nearest = after == samples_.end() ? std::prev(after) : after;
    const int64_t limit = static_cast<int64_t>(max_skew_ms) * 1000000;
    if (after != samples_.begin() && after != samples_.end() && after->time_ns != time_ns) {
      const auto before = std::prev(after);
      const int64_t left = time_ns - before->time_ns;
      const int64_t right = after->time_ns - time_ns;
      if (left <= limit && right <= limit) {
        const double fraction = static_cast<double>(left) / (after->time_ns - before->time_ns);
        return Result<MatchedAttitude>::success(
            {interpolate(before->rotation, after->rotation, fraction), std::min(left, right) / 1e6, true});
      }
      const auto selected = left <= right ? before : after;
      const int64_t skew = left <= right ? left : right;
      if (skew <= limit)
        return Result<MatchedAttitude>::success({selected->rotation, skew / 1e6, false});
    } else {
      const int64_t skew = nearest->time_ns >= time_ns ? nearest->time_ns - time_ns : time_ns - nearest->time_ns;
      if (skew <= limit)
        return Result<MatchedAttitude>::success({nearest->rotation, skew / 1e6, false});
    }
    return Result<MatchedAttitude>::failure("IMU sample exceeds maximum timestamp skew");
  }

  void clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    samples_.clear();
  }

 private:
  std::mutex mutex_;
  std::deque<TimedAttitude> samples_;
};

Matrix camera_to_world(const Quaternion& orientation, const std::array<int, 3>& axes) {
  const Matrix imu_world = as_matrix(orientation);
  Matrix out{};
  for (int imu_axis = 0; imu_axis < 3; ++imu_axis) {
    const int camera_axis = std::abs(axes[imu_axis]) - 1;
    const double sign = axes[imu_axis] > 0 ? 1 : -1;
    for (int row = 0; row < 3; ++row) out[row][camera_axis] = sign * imu_world[row][imu_axis];
  }
  return out;
}

Matrix level_camera(const Matrix& world_from_camera, bool& used_right_axis) {
  Vector forward{world_from_camera[0][2], world_from_camera[1][2], 0};
  double length = std::hypot(forward[0], forward[1]);
  used_right_axis = length < 0.1;
  if (used_right_axis) {
    // The optical axis is nearly vertical. Use the camera's right axis to
    // preserve a horizontal heading instead of normalizing a near-zero vector.
    const Vector right{world_from_camera[0][0], world_from_camera[1][0], 0};
    forward = {-right[1], right[0], 0};
    length = std::hypot(forward[0], forward[1]);
  }
  forward[0] /= length;
  forward[1] /= length;
  const Vector right{forward[1], -forward[0], 0};
  Matrix level{};
  for (int col = 0; col < 3; ++col) {
    const Vector column{world_from_camera[0][col], world_from_camera[1][col], world_from_camera[2][col]};
    level[0][col] = dot(right, column);
    level[1][col] = dot(forward, column);
    level[2][col] = column[2];
  }
  return level;
}

bool same_intrinsics(const CameraIntrinsics& a, const CameraIntrinsics& b) {
  return a.width == b.width && a.height == b.height && a.fx == b.fx && a.fy == b.fy &&
         a.cx == b.cx && a.cy == b.cy && a.k1 == b.k1 && a.k2 == b.k2 &&
         a.k3 == b.k3 && a.p1 == b.p1 && a.p2 == b.p2;
}

// Adapted from perception's 2.0 model-free candidate detector. Suspicious
// measurements remain unknown. Repetition alone never certifies a reflection.
std::vector<uint8_t> reflection_candidates(const DepthFrame& frame, const DepthMask& mask) {
  const int width = frame.width, height = frame.height;
  const size_t size = frame.depth_mm.size();
  std::vector<uint8_t> visited(size), suspect(size);
  std::vector<int> component;
  std::vector<uint16_t> values, surrounding;
  const auto eligible = [&](int i) { return mask.valid[i] && frame.depth_mm[i] <= 1800; };
  for (int seed = 0; seed < static_cast<int>(size); ++seed) {
    if (visited[seed] || !eligible(seed)) continue;
    component.assign(1, seed);
    visited[seed] = 1;
    int x0 = seed % width, x1 = x0, y0 = seed / width, y1 = y0;
    for (size_t next = 0; next < component.size(); ++next) {
      const int i = component[next], x = i % width, y = i / width;
      x0 = std::min(x0, x); x1 = std::max(x1, x);
      y0 = std::min(y0, y); y1 = std::max(y1, y);
      for (int yy = std::max(0, y - 1); yy <= std::min(height - 1, y + 1); ++yy) {
        for (int xx = std::max(0, x - 1); xx <= std::min(width - 1, x + 1); ++xx) {
          const int other = yy * width + xx;
          const double tolerance = std::max(35.0, 0.025 * std::min(frame.depth_mm[i], frame.depth_mm[other]));
          if (!visited[other] && eligible(other) && std::abs(int(frame.depth_mm[i]) - int(frame.depth_mm[other])) <= tolerance) {
            visited[other] = 1;
            component.push_back(other);
          }
        }
      }
    }
    if (component.size() < 12) continue;
    // An island test needs its surrounding context inside the image. A surface
    // cropped by the field of view cannot be classified from a clipped halo.
    if (x0 < 14 || y0 < 14 || x1 + 14 >= width || y1 + 14 >= height) continue;
    // Count the union of 14-pixel square halos, excluding the 2-pixel core.
    // Difference rows keep the cost bounded for large connected surfaces.
    const int left = std::max(0, x0 - 14), right = std::min(width - 1, x1 + 14);
    const int top = std::max(0, y0 - 14), bottom = std::min(height - 1, y1 + 14);
    const int row_width = right - left + 2, rows = bottom - top + 1;
    std::vector<int> outer(static_cast<size_t>(row_width) * rows), inner(outer.size());
    for (int pixel : component) {
      const int x = pixel % width - left, y = pixel / width - top;
      for (int dy = -14; dy <= 14; ++dy) {
        const int yy = y + dy;
        if (yy < 0 || yy >= rows) continue;
        const int row = yy * row_width;
        ++outer[row + std::max(0, x - 14)];
        --outer[row + std::min(row_width - 1, x + 15)];
        if (std::abs(dy) <= 2) {
          ++inner[row + std::max(0, x - 2)];
          --inner[row + std::min(row_width - 1, x + 3)];
        }
      }
    }
    surrounding.clear();
    int halo = 0;
    for (int y = 0; y < rows; ++y) {
      int outside = 0, inside = 0;
      for (int x = 0; x < row_width - 1; ++x) {
        outside += outer[y * row_width + x];
        inside += inner[y * row_width + x];
        if (!outside || inside) continue;
        ++halo;
        const int pixel = (y + top) * width + x + left;
        if (mask.valid[pixel]) surrounding.push_back(frame.depth_mm[pixel]);
      }
    }
    if (halo < 24) continue;
    const double invalid_fraction = 1 - static_cast<double>(surrounding.size()) / halo;
    bool flagged = invalid_fraction >= 0.78;
    if (!flagged && invalid_fraction >= 0.60 && surrounding.size() >= 24) {
      values.clear();
      for (int pixel : component) values.push_back(frame.depth_mm[pixel]);
      auto middle = values.begin() + values.size() / 2;
      auto context_middle = surrounding.begin() + surrounding.size() / 2;
      std::nth_element(values.begin(), middle, values.end());
      std::nth_element(surrounding.begin(), context_middle, surrounding.end());
      flagged = int(*context_middle) - int(*middle) >= 250;
    }
    if (flagged) for (int pixel : component) suspect[pixel] = 1;
  }
  return suspect;
}

class VoxelVolume {
 public:
  explicit VoxelVolume(const Settings& settings)
      : low_{{kGridXMinM, kGridYMinM, settings.min_height_m}},
        high_{{kGridXMinM + kGridCols * kCellSizeM, kGridYMinM + kGridRows * kCellSizeM, settings.max_height_m}},
        shape_{{kFineCols, kFineRows, static_cast<int>(std::ceil((settings.max_height_m - settings.min_height_m) / kVoxelM))}},
        origin_{{0, 0, settings.camera_height_m}},
        hits_(static_cast<size_t>(shape_[0]) * shape_[1] * shape_[2]), free_(hits_.size()) {}

  void clear() {
    std::fill(hits_.begin(), hits_.end(), 0);
    std::fill(free_.begin(), free_.end(), uint8_t{0});
  }

  void observe(const Vector& endpoint) {
    for (double coordinate : endpoint) if (!std::isfinite(coordinate)) return;
    std::array<int, 3> terminal{};
    if (locate(endpoint, terminal)) ++hits_[index(terminal)];
    Vector direction{};
    double entry = 0, exit = 1;
    for (int axis = 0; axis < 3; ++axis) {
      direction[axis] = endpoint[axis] - origin_[axis];
      if (std::abs(direction[axis]) < 1e-12) {
        if (origin_[axis] < low_[axis] || origin_[axis] >= high_[axis]) return;
      } else {
        double first = (low_[axis] - origin_[axis]) / direction[axis];
        double last = (high_[axis] - origin_[axis]) / direction[axis];
        if (first > last) std::swap(first, last);
        entry = std::max(entry, first);
        exit = std::min(exit, last);
      }
    }
    if (entry >= exit) return;
    const double length = std::sqrt(dot(direction, direction));
    const double free_limit = std::min(exit, 1 - 0.03 / length);
    if (entry >= free_limit) return;
    std::array<int, 3> cell{}, step{};
    Vector crossing{}, increment{};
    for (int axis = 0; axis < 3; ++axis) {
      const double start = origin_[axis] + (entry + 1e-10) * direction[axis];
      cell[axis] = std::clamp(static_cast<int>(std::floor((start - low_[axis]) / kVoxelM)), 0, shape_[axis] - 1);
      step[axis] = direction[axis] > 0 ? 1 : -1;
      if (std::abs(direction[axis]) < 1e-12) {
        crossing[axis] = increment[axis] = std::numeric_limits<double>::infinity();
      } else {
        const double boundary = low_[axis] + (cell[axis] + (step[axis] > 0 ? 1 : 0)) * kVoxelM;
        crossing[axis] = (boundary - origin_[axis]) / direction[axis];
        increment[axis] = kVoxelM / std::abs(direction[axis]);
      }
    }
    const int bound = shape_[0] + shape_[1] + shape_[2] + 3;
    for (int iteration = 0; iteration < bound; ++iteration) {
      const double next = std::min({crossing[0], crossing[1], crossing[2], exit});
      // Only certify a voxel when the ray exits it before the measured surface.
      if (next <= free_limit + 1e-12) free_[index(cell)] = 1;
      if (next >= free_limit - 1e-12 || next >= exit - 1e-12) break;
      for (int axis = 0; axis < 3; ++axis) {
        if (crossing[axis] <= next + 1e-12) {
          cell[axis] += step[axis];
          crossing[axis] += increment[axis];
        }
        if (cell[axis] < 0 || cell[axis] >= shape_[axis]) return;
      }
    }
  }

  void summarize(int min_points, SpatialGrid& grid) const {
    for (int y = 0; y < kFineRows; ++y) {
      for (int x = 0; x < kFineCols; ++x) {
        bool occupied = false, observed_free = true;
        for (int z = 0; z < shape_[2]; ++z) {
          const size_t voxel = index({x, y, z});
          if (hits_[voxel] >= static_cast<uint32_t>(min_points)) {
            occupied = true;
            ++grid.occupied_voxels;
          }
          observed_free = observed_free && free_[voxel] && hits_[voxel] == 0;
        }
        const int cell = cell_index(kGridRows - 1 - y / 4, x / 4);
        grid.fine_obstacles[(kFineRows - 1 - y) * kFineCols + x] = occupied ? 1 : 0;
        grid.obstacle_subblocks[cell] += occupied ? 1 : 0;
        grid.free_subblocks[cell] += observed_free ? 1 : 0;
      }
    }
  }

 private:
  bool locate(const Vector& point, std::array<int, 3>& cell) const {
    for (int axis = 0; axis < 3; ++axis) {
      if (point[axis] < low_[axis] || point[axis] >= high_[axis]) return false;
      const int i = static_cast<int>(std::floor((point[axis] - low_[axis]) / kVoxelM));
      if (i < 0 || i >= shape_[axis]) return false;
      cell[axis] = i;
    }
    return true;
  }
  size_t index(const std::array<int, 3>& cell) const {
    return static_cast<size_t>(cell[0]) + shape_[0] * (cell[1] + static_cast<size_t>(shape_[1]) * cell[2]);
  }
  Vector low_, high_;
  std::array<int, 3> shape_;
  Vector origin_;
  std::vector<uint32_t> hits_;
  std::vector<uint8_t> free_;
};

std::string escape_json(const std::string& text) {
  std::ostringstream out;
  for (unsigned char byte : text) {
    if (byte == '"' || byte == '\\') out << '\\' << static_cast<char>(byte);
    else if (byte < 32) out << "\\u" << std::hex << std::setfill('0') << std::setw(4) << int(byte) << std::dec;
    else out << static_cast<char>(byte);
  }
  return out.str();
}

template <typename Container>
void json_matrix(std::ostream& out, const Container& values, int columns) {
  out << '[';
  for (size_t i = 0; i < values.size(); ++i) {
    if (i) out << ',';
    if (i % columns == 0) out << '[';
    out << static_cast<int>(values[i]);
    if (i % columns == columns - 1) out << ']';
  }
  out << ']';
}
}  // namespace

struct Processor::State {
  Config config;
  Settings settings;
  AttitudeBuffer attitudes;
  std::unique_ptr<ImuAdapter> decoder;
  std::optional<DepthCameraModel> camera;
  DepthMask mask;
  VoxelVolume volume;
  std::vector<GroundPoint> points;
  std::unique_ptr<HeightView> height_view;

  State(const Config& config_value, const Settings& settings_value)
      : config(config_value), settings(settings_value), volume(settings_value) {}
};

Processor::Processor(std::unique_ptr<State> state) : state_(std::move(state)) {}
Processor::~Processor() { if (state_->decoder) state_->decoder->stop(); }

Result<std::unique_ptr<Processor>> Processor::create_aligned(const Config& config, const Settings& settings) {
  using Output = Result<std::unique_ptr<Processor>>;
  const auto checked = parse_config(format_config(config), config, true);
  if (!checked) return Output::failure(checked.error());
  if (!std::isfinite(settings.camera_height_m) || settings.camera_height_m <= 0 || settings.camera_height_m > 10 ||
      !std::isfinite(settings.min_height_m) || !std::isfinite(settings.max_height_m) ||
      settings.min_height_m < 0 || settings.max_height_m <= settings.min_height_m || settings.max_height_m > 10)
    return Output::failure("invalid camera height or spatial height interval");
  if (settings.k < 1 || settings.k > 16 || settings.min_voxel_points < 1 ||
      settings.max_imu_skew_ms < 1 || settings.max_imu_skew_ms > 1000)
    return Output::failure("invalid K, minimum voxel support or IMU skew limit");
  return Output::success(std::unique_ptr<Processor>(new Processor(std::make_unique<State>(config, settings))));
}

Result<std::unique_ptr<Processor>> Processor::create(const Config& config, const Settings& settings) {
  using Output = Result<std::unique_ptr<Processor>>;
  if (!config.imu.axes_in_camera) return Output::failure("imu.axes_in_camera must be explicitly configured");
  auto aligned = create_aligned(config, settings);
  if (!aligned) return aligned;
  auto processor = std::move(aligned.value());
  processor->state_->decoder = make_wit_ble_imu_adapter();
  State* state = processor->state_.get();
  const auto started = state->decoder->start([state](const ImuSample& sample) { state->attitudes.push(sample); });
  if (!started) return Output::failure(started.message);
  return Output::success(std::move(processor));
}

Status Processor::push_imu_sample(const ImuSample& sample) {
  if (!state_->decoder) return Status::failure("expected a calibrated camera pose");
  return state_->attitudes.push(sample);
}
void Processor::push_imu_notify(const uint8_t* bytes, size_t size, int64_t received_ns) {
  if (state_->decoder) state_->decoder->push_notify(bytes, size, received_ns);
}

void Processor::reset() {
  state_->camera.reset();
  if (!state_->decoder) return;
  state_->decoder->stop();
  state_->attitudes.clear();
  State* state = state_.get();
  state_->decoder->start([state](const ImuSample& sample) { state->attitudes.push(sample); });
}

SpatialGrid Processor::process(const FrameBundle& bundle) {
  SpatialGrid result;
  const auto& frame = bundle.depth;
  result.frame_id = frame.frame_id;
  result.capture_time_ns = frame.capture_time_ns;
  result.k = state_->settings.k;
  result.camera_height_m = state_->settings.camera_height_m;
  if (!bundle.calibration || !state_->decoder || frame.capture_time_ns <= 0) {
    result.message = "missing calibration, IMU input or monotonic timestamp";
    return result;
  }
  auto attitude = state_->attitudes.match(frame.capture_time_ns, state_->settings.max_imu_skew_ms);
  if (!attitude) {
    result.status = attitude.error() == "missing IMU sample" ? FrameStatus::kMissingImu : FrameStatus::kStaleImu;
    result.message = attitude.error();
    return result;
  }
  const Matrix world = camera_to_world(attitude.value().rotation, *state_->config.imu.axes_in_camera);
  result = project(frame, bundle.calibration->depth, bundle.calibration->depth_meaning, world, nullptr, nullptr);
  result.imu_skew_ms = attitude.value().skew_ms;
  result.imu_interpolated = attitude.value().interpolated;
  return result;
}

SpatialGrid Processor::process_aligned(const DepthFrame& frame, const CameraIntrinsics& intrinsics,
                                       DepthMeaning meaning, const CameraRotationEstimate& pose,
                                       OccupancyGrid* travel, HeightGrid* height) {
  if (travel) {
    *travel = OccupancyGrid{};
    travel->source_frame_id = frame.frame_id;
    travel->capture_time_ns = frame.capture_time_ns;
    travel->intrinsics_id = intrinsics.id;
    travel->imu_depth = true;
  }
  if (height) {
    *height = HeightGrid{};
    height->source_frame_id = frame.frame_id;
    height->capture_time_ns = frame.capture_time_ns;
  }
  SpatialGrid result;
  result.frame_id = frame.frame_id;
  result.capture_time_ns = frame.capture_time_ns;
  const auto& r = pose.reference_from_camera;
  // Reference camera (right, down, forward) -> local (right, forward, up).
  const Matrix world{{{r[0],r[1],r[2]}, {r[6],r[7],r[8]}, {-r[3],-r[4],-r[5]}}};
  const auto& x = world[0];
  const auto& y = world[1];
  const Vector z{{x[1]*y[2]-x[2]*y[1], x[2]*y[0]-x[0]*y[2], x[0]*y[1]-x[1]*y[0]}};
  const bool valid = std::abs(dot(x,x)-1) < 1e-6 && std::abs(dot(y,y)-1) < 1e-6 &&
                     std::abs(dot(x,y)) < 1e-6 && std::abs(dot(world[2],world[2])-1) < 1e-6 &&
                     std::abs(dot(z,world[2])-1) < 1e-6;
  if (pose.code != CameraRotationCode::kOk || !valid || pose.frame_id != frame.frame_id ||
      pose.capture_time_ns != frame.capture_time_ns || frame.capture_time_ns <= 0 || !frame.frame_id) {
    result.status = FrameStatus::kMissingImu;
    result.message = pose.code == CameraRotationCode::kOk ? "invalid or mismatched pose" :
                     camera_rotation_code_name(pose.code);
  } else {
    result = project(frame, intrinsics, meaning, world, travel, height);
    result.imu_skew_ms = std::abs(double(pose.nearest_delta_ns)) / 1e6;
    result.imu_interpolated = pose.interpolated;
  }
  result.relative_pose = true;
  const GridStatus status = result.ready() ? GridStatus::kOk :
      result.status == FrameStatus::kMissingImu ? GridStatus::kPoseUnavailable : GridStatus::kNoCalibration;
  if (travel) {
    travel->status = status;
    travel->cells = result.states;
    travel->ground.failure = result.message;
  }
  if (height) height->status = status;
  return result;
}

SpatialGrid Processor::project(const DepthFrame& frame, const CameraIntrinsics& intrinsics, DepthMeaning meaning,
                               const Matrix& world, OccupancyGrid* travel, HeightGrid* height) {
  SpatialGrid result;
  result.frame_id = frame.frame_id;
  result.capture_time_ns = frame.capture_time_ns;
  result.k = state_->settings.k;
  result.camera_height_m = state_->settings.camera_height_m;
  if (frame.width <= 0 || frame.height <= 0 || frame.width > 2048 || frame.height > 2048 ||
      frame.capture_time_ns <= 0 || frame.depth_mm.size() != static_cast<size_t>(frame.width) * frame.height) {
    result.message = "invalid depth frame, calibration or monotonic timestamp";
    return result;
  }
  for (double value : {intrinsics.fx, intrinsics.fy, intrinsics.cx, intrinsics.cy,
                       intrinsics.k1, intrinsics.k2, intrinsics.k3, intrinsics.p1, intrinsics.p2}) {
    if (!std::isfinite(value)) {
      result.message = "calibration contains a non-finite value";
      return result;
    }
  }
  if (frame.width != intrinsics.width || frame.height != intrinsics.height) {
    result.message = "depth dimensions do not match calibration";
    return result;
  }
  if (meaning != DepthMeaning::kOpticalAxisZ &&
      meaning != DepthMeaning::kRadialDistance) {
    result.message = "invalid depth meaning";
    return result;
  }
  if (!state_->camera || !same_intrinsics(intrinsics, state_->camera->intrinsics())) {
    auto camera = DepthCameraModel::create(intrinsics, state_->config.depth.undistort);
    if (!camera) { result.message = camera.error(); return result; }
    state_->camera = std::move(camera.value());
  }
  const Matrix level = level_camera(world, result.heading_from_camera_right);
  auto params = state_->config.depth;
  params.meaning = meaning;
  compute_depth_mask(frame, *state_->camera, params, &state_->mask);
  result.valid_pixels = state_->mask.value_valid;
  const auto suspect = reflection_candidates(frame, state_->mask);
  state_->volume.clear();
  if (height || travel) {
    state_->points.clear();
    state_->points.reserve(state_->mask.after_flying);
  }
  for (size_t pixel = 0; pixel < frame.depth_mm.size(); ++pixel) {
    if (!state_->mask.valid[pixel]) continue;
    if (suspect[pixel]) { ++result.reflection_suspect_pixels; continue; }
    ++result.filtered_pixels;
    const Point3 point = backproject(*state_->camera, pixel, frame.depth_mm[pixel], params.meaning);
    Vector local = rotate(level, {point.x, point.y, point.z});
    if (params.image_mirrored) local[0] = -local[0];
    local[2] += state_->settings.camera_height_m;
    if (height || travel) state_->points.push_back({local[0], local[1], local[2]});
    if (local[2] >= state_->settings.min_height_m && local[2] < state_->settings.max_height_m)
      ++result.points_in_height_band;
    state_->volume.observe(local);
  }
  state_->volume.summarize(state_->settings.min_voxel_points, result);
  if (travel) {
    travel->counts = {static_cast<uint32_t>(frame.depth_mm.size()), state_->mask.value_valid,
                      state_->mask.after_wrap, state_->mask.after_flying, 0};
    auto& ground = travel->ground;
    ground.ok = true;
    ground.normal = level[2];
    ground.height_m = state_->settings.camera_height_m;
    ground.pitch_deg = std::asin(std::clamp(-level[2][2], -1., 1.)) * 180 / kPi;
    ground.roll_deg = std::atan2(-level[2][0], -level[2][1]) * 180 / kPi;
    // The IMU path has no fitted plane. Count actual returns separately from voxel support.
    for (const auto& point : state_->points) {
      const double x = (point.x - kGridXMinM) / kCellSizeM;
      const double y = (point.y - kGridYMinM) / kCellSizeM;
      if (!(x >= 0 && x < kGridCols && y >= 0 && y < kGridRows)) continue;
      auto& d = travel->diag[cell_index(kGridRows - 1 - int(y), int(x))];
      ++travel->counts.in_grid;
      if (point.z >= state_->settings.min_height_m && point.z < state_->settings.max_height_m)
        ++d.band_points;
      else if (std::abs(point.z) <= state_->config.grid.ground_tolerance_m) ++d.ground_points;
      else ++d.other_points;
    }
  }
  if (height) {
    if (!state_->height_view) state_->height_view = make_height_view(state_->config);
    state_->height_view->build(state_->points, state_->settings.camera_height_m, height);
  }
  result.status = FrameStatus::kOk;
  apply_k(result, state_->settings.k);
  return result;
}

Status apply_k(SpatialGrid& grid, int k) {
  if (k < 1 || k > 16) return Status::failure("K must be in [1, 16]");
  if (!grid.ready()) return Status::failure("cannot export an incomplete depth/IMU result");
  grid.k = k;
  for (size_t i = 0; i < grid.bits.size(); ++i) {
    grid.bits[i] = grid.obstacle_subblocks[i] >= k ? 1 : 0;
    grid.states[i] = grid.bits[i] ? CellState::kOccupied :
        grid.free_subblocks[i] == kSubblocksPerCell ? CellState::kFree : CellState::kUnknown;
  }
  return Status::success();
}

std::string to_json(const SpatialGrid& grid) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::setprecision(12);
  out << "{\"ready\":" << (grid.ready() ? "true" : "false")
      << ",\"message\":\"" << escape_json(grid.message) << "\",\"pose_source\":\""
      << (grid.relative_pose ? "camera_rotation" : "imu_euler_zyx") << '"'
      << ",\"frame_id\":" << grid.frame_id << ",\"capture_time_ns\":" << grid.capture_time_ns
      << ",\"rows\":6,\"cols\":9,\"row_order\":\"far_to_near\",\"k\":" << grid.k
      << ",\"camera_height_m\":" << grid.camera_height_m << ",\"imu_skew_ms\":" << grid.imu_skew_ms
      << ",\"imu_interpolated\":" << (grid.imu_interpolated ? "true" : "false")
      << ",\"heading_from_camera_right\":" << (grid.heading_from_camera_right ? "true" : "false")
      << ",\"valid_pixels\":" << grid.valid_pixels << ",\"filtered_pixels\":" << grid.filtered_pixels
      << ",\"reflection_suspect_pixels\":" << grid.reflection_suspect_pixels
      << ",\"points_in_height_band\":" << grid.points_in_height_band
      << ",\"occupied_voxels\":" << grid.occupied_voxels << ",\"matrix\":";
  if (grid.ready()) json_matrix(out, grid.bits, kGridCols); else out << "null";
  out << ",\"states\":"; json_matrix(out, grid.states, kGridCols);
  out << ",\"obstacle_subblocks\":"; json_matrix(out, grid.obstacle_subblocks, kGridCols);
  out << ",\"free_subblocks\":"; json_matrix(out, grid.free_subblocks, kGridCols);
  out << ",\"fine_obstacles\":"; json_matrix(out, grid.fine_obstacles, kFineCols);
  out << '}';
  return out.str();
}
}  // namespace lingtouch::imu_depth
