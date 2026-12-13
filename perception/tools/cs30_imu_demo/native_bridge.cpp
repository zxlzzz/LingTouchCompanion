#include "lingtouch/perception/imu_depth.h"
#include <algorithm>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string>

using namespace lingtouch;
namespace {
thread_local std::string response;
struct Live {
  std::unique_ptr<imu_depth::Processor> processor;
};
}

extern "C" {
__declspec(dllexport) const char* level_error() { return response.c_str(); }
__declspec(dllexport) void* level_create(double height, int k) {
  try {
    auto defaults = default_config();
    if (!defaults) { response = defaults.error(); return nullptr; }
    auto config = defaults.value();
    imu_depth::Settings settings;
    settings.camera_height_m = height;
    settings.k = k;
    auto processor = imu_depth::Processor::create_aligned(config, settings);
    if (!processor) { response = processor.error(); return nullptr; }
    auto live = std::make_unique<Live>();
    live->processor = std::move(processor.value());
    return live.release();
  } catch (const std::exception& error) { response = error.what(); return nullptr; }
}

__declspec(dllexport) void level_destroy(void* handle) { delete static_cast<Live*>(handle); }

__declspec(dllexport) const char* level_process(void* handle, unsigned long long frame_id,
    long long depth_time_ns, int width, int height, const uint16_t* depth,
    const double* intrinsics, long long imu_time_ns, const double* level) {
  try {
    if (!handle || !depth || !intrinsics || !level || width <= 0 || height <= 0 || width > 2048 || height > 2048) {
      response = "invalid depth or calibration";
      return nullptr;
    }
    auto& live = *static_cast<Live*>(handle);
    CameraRotationEstimate pose;
    pose.frame_id = frame_id;
    pose.capture_time_ns = depth_time_ns;
    if (imu_time_ns > 0 && depth_time_ns > 0) {
      pose.nearest_delta_ns = imu_time_ns - depth_time_ns;
      pose.code = std::abs(pose.nearest_delta_ns) <= 100000000 ?
          CameraRotationCode::kOk : CameraRotationCode::kTimeMismatch;
    }
    std::copy_n(level, 9, pose.reference_from_camera.begin());
    DepthFrame frame;
    frame.frame_id = frame_id;
    frame.capture_time_ns = depth_time_ns;
    frame.width = width;
    frame.height = height;
    frame.depth_mm.assign(depth, depth+static_cast<size_t>(width)*height);
    CameraIntrinsics in;
    in.width = width; in.height = height;
    in.fx = intrinsics[0]; in.fy = intrinsics[1]; in.cx = intrinsics[2]; in.cy = intrinsics[3];
    in.k1 = intrinsics[4]; in.k2 = intrinsics[5]; in.k3 = intrinsics[6];
    in.p1 = intrinsics[7]; in.p2 = intrinsics[8];
    in.id = "CS30 SDK native depth; actual frame size";
    in.inferred = true;
    response = imu_depth::to_json(live.processor->process_aligned(frame, in, DepthMeaning::kOpticalAxisZ, pose));
    return response.c_str();
  } catch (const std::exception& error) { response = error.what(); return nullptr; }
}
}
