#pragma once
#include "lingtouch/config.h"
#include "lingtouch/perception/cs30_calibration.h"
#include "lingtouch/perception/depth_geometry.h"
#include <optional>

namespace lingtouch {
struct FindBox {
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
struct FindCluster {
  double radius = 0, spacing = 0;
  std::vector<Point3> points;
  std::vector<int> sizes;
};
FindCluster select_find_cluster(const std::vector<Point3>& points, double radius, double min_radius = 0, double spacing_scale = 0, int min_neighbors = 1, double border_scale = 1);

struct FindResult {
  bool ok = false;
  std::string reason;
  double x = 0, forward = 0, distance = 0, bearing = 0, cell_m = .05;
  double plane_rms = 0, width = 0, length = 0;
  int support_points = 0, target_pixels = 0, depth_points = 0;
  double cluster_radius = 0, cluster_spacing = 0;
  int candidate_points = 0, cluster_points = 0;
  std::vector<int> cluster_sizes;
  std::vector<Point3> selected_points;
  std::array<double,3> plane_normal{};
  double plane_offset = 0;
  double angle = 0, ratio = 1, max_height = 0;
  bool fallback = true, line = false, shape_ready = true;
  std::vector<GroundPoint> footprint;
  bool ground_ok = false, near = false;
  std::string cells = std::string(54, '0');
};
// Every query uses one composite RGBD exposure. RGB is VGA RGBA, never a later
// frame.
class ObjectFinder {
public:
  Status set_calibration(const cs30::Calibration &c);
  FindResult locate(const std::vector<uint16_t> &depth, const uint8_t *rgba,
                    size_t bytes, FindBox box, const Config &config,
                    double cell_m = .05, bool auto_fine = false,
                    bool contact_only = false, int category = -1, bool temporal = false) const;
  void reset_shape() const;
  void stabilize(FindResult& result, const FindParams& params, double now_ms) const;

private:
  mutable std::vector<std::vector<GroundPoint>> shape_frames_;
  mutable std::vector<GroundPoint> locked_points_;
  mutable std::vector<double> angles_;
  mutable FindResult locked_shape_;
  mutable double locked_cell_m_ = 0;
  mutable double base_angle_ = 0, base_ratio_ = 1;
  mutable double shape_x_ = 0, shape_y_ = 0, shape_time_ = 0, shown_angle_ = 0;
  cs30::Calibration calibration_;
  std::optional<DepthCameraModel> depth_model_;
  std::optional<DepthCameraModel> rgb_model_;
};
void render_find_shape(FindResult& r, const std::vector<GroundPoint>& points,
                       const FindParams& params, double requested_cell = 0, bool raster = true);
std::string find_json(const FindResult &r, bool include_points = false);
} // namespace lingtouch
