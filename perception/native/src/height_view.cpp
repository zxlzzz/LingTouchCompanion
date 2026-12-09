#include "lingtouch/modules.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace lingtouch {
namespace {

// 每个正视格再分成 4×4 个小块。整数索引从左下角起算，输出 row 0 在顶部。
struct Patch {
  int cell;
  uint16_t bit;
};

bool locate(double x, double z, Patch* patch) {
  constexpr int width = kGridCols * kSubblocksPerSide;
  constexpr int height = kGridRows * kSubblocksPerSide;
  // 先缩放再平移，避免 -1.4 m 这类边界因减去负数后舍入落到前一列。
  constexpr double scale = 1.0 / kSubblockSizeM;
  const double sx = x * scale - kGridXMinM * scale;
  const double sz = z * scale;
  if (!(sx >= 0 && sx < width && sz >= 0 && sz < height)) return false;
  const int ix = static_cast<int>(sx);
  const int iz = static_cast<int>(sz);
  patch->cell = cell_index(kGridRows - 1 - iz / kSubblocksPerSide, ix / kSubblocksPerSide);
  const int bit = (iz % kSubblocksPerSide) * kSubblocksPerSide + ix % kSubblocksPerSide;
  patch->bit = static_cast<uint16_t>(1u << bit);
  return true;
}

class ProjectedHeightView final : public HeightView {
 public:
  explicit ProjectedHeightView(const Config& config)
      : forward_(config.height_view.max_forward_m), grid_params_(config.grid) {
    // 以最多 40 cm 一层采样深度，另查最远端面。只使用回波之前的射线段。
    const int count = static_cast<int>(std::ceil(forward_ / kCellSizeM));
    for (int i = 0; i < count; ++i) planes_.push_back(forward_ * (i + 0.5) / count);
    planes_.push_back(forward_);
  }

  void build(const std::vector<GroundPoint>& points, HeightGrid* grid) override {
    // 只有回波点时能定位障碍，但不能猜测本帧镜头高度去证明空间为空。
    build(points, std::numeric_limits<double>::quiet_NaN(), grid);
  }

  void build(const std::vector<GroundPoint>& points, double camera_height_m, HeightGrid* grid) override {
    std::array<size_t, kGridCells> hits{};
    // 正视投影累积本帧可见空域；各深度层共同提供覆盖证据。
    std::array<uint16_t, kGridCells> coverage{};
    for (const GroundPoint& p : points) {
      if (!(p.y >= 0) || !std::isfinite(p.y) || !std::isfinite(p.x) || !std::isfinite(p.z)) continue;
      Patch patch;
      if (p.y <= forward_ && p.z > grid_params_.ground_tolerance_m && locate(p.x, p.z, &patch)) {
        ++hits[patch.cell];
      }
      if (!std::isfinite(camera_height_m) || p.y <= 0) continue;
      const double dx = p.x / p.y;
      const double dz = (p.z - camera_height_m) / p.y;
      for (size_t i = 0; i < planes_.size() && planes_[i] < p.y; ++i) {
        const double y = planes_[i];
        if (locate(dx * y, camera_height_m + dz * y, &patch)) coverage[patch.cell] |= patch.bit;
      }
    }

    grid->cells.fill(CellState::kUnknown);
    constexpr uint16_t all_patches = 0xffff;
    static_assert(kSubblocksPerCell == 16, "coverage mask needs 16 patches");
    for (int cell = 0; cell < kGridCells; ++cell) {
      if (hits[cell] > 0) {
        // 零星回波也会否决空闲；达到障碍点数门槛才报 1。
        if (hits[cell] >= grid_params_.obstacle_min_points) grid->cells[cell] = CellState::kOccupied;
        continue;
      }
      // 16 个投影小块均须有有效回波之前的射线证据。
      // 0 表示已观测投影部分空闲，未观测的深度区间不作空闲保证。
      if (coverage[cell] == all_patches) grid->cells[cell] = CellState::kFree;
    }
    grid->status = GridStatus::kOk;
  }

 private:
  double forward_;
  GridParams grid_params_;
  std::vector<double> planes_;
};

}  // namespace

std::unique_ptr<HeightView> make_height_view(const Config& config) {
  return std::make_unique<ProjectedHeightView>(config);
}

}  // namespace lingtouch
