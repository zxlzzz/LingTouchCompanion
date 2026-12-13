#include "lingtouch/perception/imu_depth.h"

#include <cctype>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

using Fields = std::map<std::string, std::string>;

namespace {
std::string trim(const std::string& text) {
  const auto first = text.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

Fields read_fields(const std::string& filename, const std::set<std::string>& allowed) {
  std::ifstream file(filename);
  if (!file) throw std::runtime_error("cannot open configuration: " + filename);
  Fields fields;
  std::string line;
  while (std::getline(file, line)) {
    line = trim(line.substr(0, line.find('#')));
    if (line.empty()) continue;
    const auto split = line.find('=');
    if (split == std::string::npos) throw std::runtime_error("configuration requires key = value");
    const auto key = trim(line.substr(0, split));
    if (!allowed.count(key)) throw std::runtime_error("unknown configuration key: " + key);
    if (!fields.emplace(key, trim(line.substr(split + 1))).second)
      throw std::runtime_error("duplicate configuration key: " + key);
  }
  return fields;
}

double number(const Fields& fields, const std::string& key, std::optional<double> fallback = std::nullopt) {
  auto found = fields.find(key);
  if (found == fields.end()) {
    if (fallback) return *fallback;
    throw std::runtime_error("missing numeric field: " + key);
  }
  size_t used = 0;
  const double value = std::stod(found->second, &used);
  if (used != found->second.size() || !std::isfinite(value))
    throw std::runtime_error("invalid finite number: " + key);
  return value;
}

int integer(const Fields& fields, const std::string& key, std::optional<int> fallback = std::nullopt) {
  const double value = number(fields, key, fallback ? std::optional<double>(*fallback) : std::nullopt);
  if (std::floor(value) != value || value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
    throw std::runtime_error("invalid integer: " + key);
  return static_cast<int>(value);
}

std::vector<uint16_t> read_depth(const std::string& filename, size_t pixels) {
  std::ifstream file(filename, std::ios::binary | std::ios::ate);
  if (!file || file.tellg() != static_cast<std::streamoff>(pixels * 2))
    throw std::runtime_error("depth file must contain exactly width * height little-endian uint16 values");
  file.seekg(0);
  std::vector<uint16_t> result(pixels);
  std::vector<unsigned char> bytes(pixels * 2);
  if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
    throw std::runtime_error("unable to read complete depth frame");
  for (size_t i = 0; i < pixels; ++i) result[i] = uint16_t(bytes[i * 2] | (uint16_t(bytes[i * 2 + 1]) << 8));
  return result;
}

void read_notifications(lingtouch::imu_depth::Processor& processor, const std::string& filename) {
  std::ifstream file(filename);
  if (!file) throw std::runtime_error("cannot open IMU notification log");
  std::string line;
  while (std::getline(file, line)) {
    line = trim(line.substr(0, line.find('#')));
    if (line.empty()) continue;
    std::istringstream input(line);
    int64_t time_ns = 0;
    std::string hex, extra;
    if (!(input >> time_ns >> hex) || (input >> extra) || time_ns <= 0 || hex.size() % 2 || hex.size() > 8192)
      throw std::runtime_error("IMU line requires positive time_ns and an even-length hex notification");
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i < hex.size(); i += 2) {
      if (!std::isxdigit(static_cast<unsigned char>(hex[i])) || !std::isxdigit(static_cast<unsigned char>(hex[i + 1])))
        throw std::runtime_error("invalid hexadecimal IMU notification");
      bytes.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    }
    processor.push_imu_notify(bytes.data(), bytes.size(), time_ns);
  }
}

void read_euler_samples(lingtouch::imu_depth::Processor& processor, const std::string& filename) {
  std::ifstream file(filename);
  if (!file) throw std::runtime_error("cannot open Euler sample log");
  std::string line;
  while (std::getline(file, line)) {
    line = trim(line.substr(0, line.find('#')));
    if (line.empty()) continue;
    std::istringstream input(line);
    lingtouch::ImuSample sample;
    std::string extra;
    if (!(input >> sample.time_ns >> sample.euler_deg[0] >> sample.euler_deg[1] >> sample.euler_deg[2]) || (input >> extra))
      throw std::runtime_error("Euler line requires time_ns roll_deg pitch_deg yaw_deg");
    const auto accepted = processor.push_imu_sample(sample);
    if (!accepted) throw std::runtime_error(accepted.message);
  }
}
}  // namespace

int main(int argc, char** argv) {
  try {
    Fields args;
    const std::set<std::string> allowed{"--depth", "--imu", "--imu-euler", "--camera", "--settings", "--time-ns", "--k", "--height"};
    if (argc == 2 && std::string(argv[1]) == "--help") {
      std::cout << "imu_depth_cli --depth frame.raw --imu imu.txt --camera camera.conf "
                   "--settings simulation.conf --time-ns 1000000000 [--k 3] [--height 1.7]\n"
                   "Alternatively, --imu-euler samples.txt accepts time_ns roll pitch yaw in degrees.\n";
      return 0;
    }
    for (int i = 1; i < argc; i += 2) {
      if (i + 1 >= argc || !allowed.count(argv[i]) || !args.emplace(argv[i], argv[i + 1]).second)
        throw std::runtime_error("invalid or duplicated command line option; use --help");
    }
    for (const auto* key : {"--depth", "--camera", "--settings", "--time-ns"}) {
      if (!args.count(key)) throw std::runtime_error(std::string("missing option: ") + key);
    }
    if (args.count("--imu") + args.count("--imu-euler") != 1)
      throw std::runtime_error("supply exactly one of --imu and --imu-euler");
    const auto camera_fields = read_fields(args.at("--camera"),
        {"width", "height", "fx", "fy", "cx", "cy", "k1", "k2", "p1", "p2", "k3"});
    lingtouch::CameraIntrinsics intrinsics;
    intrinsics.width = integer(camera_fields, "width");
    intrinsics.height = integer(camera_fields, "height");
    if (intrinsics.width <= 0 || intrinsics.height <= 0 || intrinsics.width > 2048 || intrinsics.height > 2048)
      throw std::runtime_error("unsupported depth dimensions");
    intrinsics.fx = number(camera_fields, "fx");
    intrinsics.fy = number(camera_fields, "fy");
    intrinsics.cx = number(camera_fields, "cx");
    intrinsics.cy = number(camera_fields, "cy");
    intrinsics.k1 = number(camera_fields, "k1", 0);
    intrinsics.k2 = number(camera_fields, "k2", 0);
    intrinsics.p1 = number(camera_fields, "p1", 0);
    intrinsics.p2 = number(camera_fields, "p2", 0);
    intrinsics.k3 = number(camera_fields, "k3", 0);
    intrinsics.id = "offline-explicit-calibration";

    const auto fields = read_fields(args.at("--settings"),
        {"imu.axes_in_camera", "camera.height_m", "spatial.min_height_m", "spatial.max_height_m",
         "grid.k", "grid.min_voxel_points", "imu.max_skew_ms", "depth.meaning", "depth.undistort"});
    auto defaults = lingtouch::default_config();
    if (!defaults) throw std::runtime_error(defaults.error());
    std::ostringstream overrides;
    for (const auto* key : {"imu.axes_in_camera", "depth.meaning", "depth.undistort"}) {
      const auto found = fields.find(key);
      if (found != fields.end()) overrides << key << " = " << found->second << '\n';
    }
    auto config = lingtouch::parse_config(overrides.str(), defaults.value(), false);
    if (!config) throw std::runtime_error(config.error());
    lingtouch::imu_depth::Settings settings;
    settings.camera_height_m = args.count("--height") ? number(args, "--height") : number(fields, "camera.height_m", 1.7);
    settings.min_height_m = number(fields, "spatial.min_height_m", 0.15);
    settings.max_height_m = number(fields, "spatial.max_height_m", 2.4);
    settings.k = args.count("--k") ? integer(args, "--k") : integer(fields, "grid.k", 3);
    settings.min_voxel_points = integer(fields, "grid.min_voxel_points", 4);
    settings.max_imu_skew_ms = integer(fields, "imu.max_skew_ms", 100);
    auto created = lingtouch::imu_depth::Processor::create(config.value(), settings);
    if (!created) throw std::runtime_error(created.error());
    auto processor = std::move(created.value());
    if (args.count("--imu")) read_notifications(*processor, args.at("--imu"));
    else read_euler_samples(*processor, args.at("--imu-euler"));
    auto calibration = std::make_shared<lingtouch::CameraCalibration>();
    calibration->depth = intrinsics;
    calibration->depth_meaning = config.value().depth.meaning;
    lingtouch::FrameBundle bundle;
    bundle.calibration = calibration;
    bundle.depth.width = intrinsics.width;
    bundle.depth.height = intrinsics.height;
    bundle.depth.frame_id = 1;
    size_t used = 0;
    bundle.depth.capture_time_ns = std::stoll(args.at("--time-ns"), &used);
    if (used != args.at("--time-ns").size()) throw std::runtime_error("invalid nanosecond timestamp");
    bundle.depth.depth_mm = read_depth(args.at("--depth"), static_cast<size_t>(intrinsics.width) * intrinsics.height);
    const auto result = processor->process(bundle);
    std::cout << lingtouch::imu_depth::to_json(result) << '\n';
    return result.ready() ? 0 : 3;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 2;
  }
}
