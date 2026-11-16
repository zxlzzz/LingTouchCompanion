#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace harmony_travel {

struct Calibration {
  int width = 0, height = 0;
  double fx = 0, fy = 0, cx = 0, cy = 0;
  double k1 = 0, k2 = 0, p1 = 0, p2 = 0, k3 = 0;
  std::string id;
};

struct Sample {
  uint64_t id = 0;
  int64_t time_ns = 0;
  std::vector<uint16_t> depth_mm;
};

struct Result {
  std::string cells;
  std::string error;
};

Result Process(const Calibration& calibration, Sample current, std::vector<Sample> recent);

}  // namespace harmony_travel
