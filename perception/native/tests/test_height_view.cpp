#include <algorithm>
#include <limits>

#include "lingtouch/modules.h"
#include "test_harness.h"

using namespace lingtouch;

LT_TEST(project_returns_and_reuse_output) {
  Config config = default_config().value();
  config.height_view.max_forward_m = 1.4;
  auto view = make_height_view(config);
  HeightGrid grid;
  const size_t threshold = config.grid.obstacle_min_points;
  std::vector<GroundPoint> points(threshold, {-0.4, 0.5, 0.75});  // 左下方、身前第一米
  points.insert(points.end(), threshold, {1.7, 1.4, 2.39});        // 右上角、最远端面
  points.insert(points.end(), threshold, {-1.8, 0.2, 0.10});      // 左下角
  points.insert(points.end(), threshold, {0, 0.8, config.grid.ground_tolerance_m});
  points.insert(points.end(), threshold, {0, 1.401, 1.2});
  points.insert(points.end(), threshold, {0, -0.1, 1.2});
  points.insert(points.end(), threshold, {0, 1.0, 2.4});
  points.insert(points.end(), threshold, {1.8, 1.0, 1.0});
  points.insert(points.end(), threshold, {std::numeric_limits<double>::quiet_NaN(), 1, 1});
  view->build(points, &grid);
  LT_CHECK(grid.status == GridStatus::kOk);
  LT_CHECK(grid.cells[cell_index(4, 3)] == CellState::kOccupied);
  LT_CHECK(grid.cells[cell_index(0, 8)] == CellState::kOccupied);
  LT_CHECK(grid.cells[cell_index(5, 0)] == CellState::kOccupied);
  LT_CHECK(std::count(grid.cells.begin(), grid.cells.end(), CellState::kUnknown) == kGridCells - 3);
  view->build({}, &grid);
  LT_CHECK(std::count(grid.cells.begin(), grid.cells.end(), CellState::kUnknown) == kGridCells);
}

LT_TEST(free_requires_ray_coverage_and_no_obstacle_returns) {
  const Config config = default_config().value();
  auto view = make_height_view(config);
  constexpr double camera_height = 1.4;
  // 构造真实射线几何：穿过中央格各层 16 个小块的射线都在投影区之外才返回。
  std::vector<GroundPoint> rays;
  for (double y : {0.2, 0.6, 1.0, 1.4, 1.8, 2.0}) {
    for (int i = 0; i < 4; ++i) {
      for (int j = 0; j < 4; ++j) {
        const double x = -0.15 + i * 0.1;
        const double z = 1.25 + j * 0.1;
        rays.push_back({3 * x / y, 3, camera_height + 3 * (z - camera_height) / y});
      }
    }
  }
  HeightGrid grid;
  const int center = cell_index(2, 4);
  view->build(rays, camera_height, &grid);
  LT_CHECK(grid.cells[center] == CellState::kFree);
  LT_CHECK(grid.cells[cell_index(0, 0)] == CellState::kUnknown);
  view->build(rays, &grid);
  LT_CHECK(grid.cells[center] == CellState::kUnknown);
  rays.push_back({0, 0.5, camera_height});
  view->build(rays, camera_height, &grid);
  LT_CHECK(grid.cells[center] == CellState::kUnknown);
  rays.insert(rays.end(), config.grid.obstacle_min_points, {0, 0.5, camera_height});
  view->build(rays, camera_height, &grid);
  LT_CHECK(grid.cells[center] == CellState::kOccupied);

  // 近处回波就在首个采样面之前，后方没有任何通视依据。
  for (auto& p : rays) {
    const double fraction = 0.1 / p.y;
    p = {fraction * p.x, 0.1, camera_height + fraction * (p.z - camera_height)};
  }
  view->build(rays, camera_height, &grid);
  LT_CHECK(std::count(grid.cells.begin(), grid.cells.end(), CellState::kFree) == 0);
}

LT_TEST(finite_view_free_projection_and_obstacle_priority) {
  const Config config = default_config().value();
  auto view = make_height_view(config);
  constexpr double camera_height = 1.0;
  const int cell = cell_index(3, 1);
  std::vector<GroundPoint> rays;
  // 左侧格在远处可见，近处落在视野外；回波位于 2 m 之外。
  for (int x = 0; x < 4; ++x) {
    for (int z = 0; z < 4; ++z) {
      const double px = -1.35 + x * 0.1;
      const double pz = 0.85 + z * 0.1;
      rays.push_back({px * 1.5, 3.0, camera_height + (pz - camera_height) * 1.5});
    }
  }
  HeightGrid grid;
  view->build(rays, camera_height, &grid);
  LT_CHECK(grid.cells[cell] == CellState::kFree);
  LT_CHECK(grid.cells[cell_index(0, 8)] == CellState::kUnknown);
  // 一条射线重复再多次也不能伪造完整空间覆盖。
  view->build(std::vector<GroundPoint>(100, rays.front()), camera_height, &grid);
  LT_CHECK(grid.cells[cell] == CellState::kUnknown);
  rays.insert(rays.end(), config.grid.obstacle_min_points, {-1.2, 0.5, 1.0});
  view->build(rays, camera_height, &grid);
  LT_CHECK(grid.cells[cell] == CellState::kOccupied);
  view->build({}, camera_height, &grid);
  LT_CHECK(std::count(grid.cells.begin(), grid.cells.end(), CellState::kUnknown) == kGridCells);
}

LT_TEST_MAIN()
