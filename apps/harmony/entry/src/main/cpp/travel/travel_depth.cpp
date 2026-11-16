#include "travel_depth.h"

#include <mutex>
#include <optional>
#include <utility>

#include "lingtouch/perception/depth_review.h"

namespace harmony_travel {
namespace {

lingtouch::DepthFrame Frame(const Calibration& calibration, Sample sample) {
  lingtouch::DepthFrame frame;
  frame.frame_id = sample.id;
  frame.capture_time_ns = sample.time_ns;
  frame.width = calibration.width;
  frame.height = calibration.height;
  frame.depth_mm = std::move(sample.depth_mm);
  frame.intrinsics_id = calibration.id;
  return frame;
}

}  // namespace

Result Process(const Calibration& calibration, Sample current, std::vector<Sample> recent) {
  static const auto config = lingtouch::default_config();
  if (!config) return {{}, "出行参数加载失败"};
  if (calibration.width != 640 || calibration.height != 480 || current.depth_mm.size() != 640 * 480) {
    return {{}, "出行需要 CS30 的 640×480 深度画面"};
  }

  static std::mutex mutex;
  static std::optional<lingtouch::DepthCameraModel> camera;
  std::lock_guard<std::mutex> lock(mutex);
  if (!camera || camera->intrinsics().id != calibration.id) {
    const lingtouch::CameraIntrinsics intrinsics{
        calibration.width, calibration.height, calibration.fx, calibration.fy,
        calibration.cx, calibration.cy, calibration.k1, calibration.k2,
        calibration.p1, calibration.p2, calibration.k3, calibration.id};
    auto model = lingtouch::DepthCameraModel::create(intrinsics, config.value().depth.undistort);
    if (!model) return {{}, "出行无法使用当前相机标定"};
    camera = std::move(model.value());
  }

  std::vector<lingtouch::DepthFrame> history;
  for (auto& sample : recent) {
    if (sample.depth_mm.size() == current.depth_mm.size()) {
      history.push_back(Frame(calibration, std::move(sample)));
    }
  }
  lingtouch::DepthReview review(config.value());
  const auto grid = review.process(Frame(calibration, std::move(current)), *camera, {}, &history);
  if (grid.status != lingtouch::GridStatus::kOk) {
    return {{}, "未识别到地面，请让相机朝向前方地面"};
  }
  // PR #9's realtime export uses K=3 occupied 10 cm subcells per 40 cm cell.
  constexpr uint8_t kMinOccupiedSubcells = 3;
  std::string cells;
  cells.reserve(grid.evidence.obstacle.size());
  for (auto count : grid.evidence.obstacle) {
    cells.push_back(count >= kMinOccupiedSubcells ? '1' : '0');
  }
  return {std::move(cells), {}};
}

}  // namespace harmony_travel
