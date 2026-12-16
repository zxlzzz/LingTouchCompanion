#pragma once

#include <atomic>
#include <mutex>
#include <sstream>

#include "imu_input.h"
#include "rotation_session.h"
#include "lingtouch/engine.h"
#include "lingtouch/recording.h"

namespace lingtouch {

// File preparation/draining is serialized on the control worker. Sensor routes
// hold only the short in-memory routing lock, never a disk operation or join.
class DebugRecording {
 public:
  Status start(Engine& engine, const std::string& directory, const std::string& note) {
    std::lock_guard<std::mutex> control(control_mutex_);
    if (active_) return Status::failure("已经在录制");
    const auto started = recorder_->start(directory, format_config(engine.config()), note);
    if (!started) return started;
    {
      std::lock_guard<std::mutex> route(route_mutex_);
      active_ = true;
    }
    // All routes that chose live processing have returned before this reset.
    engine.reset_stream();
    engine.intrinsics(); // Wait for any old live inference to leave its pipeline.
    return Status::success();
  }

  Status stop(ImuInput& imu) {
    std::lock_guard<std::mutex> control(control_mutex_);
    {
      std::lock_guard<std::mutex> route(route_mutex_);
      if (active_) imu.start(on_sample_); // Discard any pre-recording partial BLE packet.
      active_ = false;
    }
    return recorder_->stop();
  }

  // Zero height explicitly restores the original live pipeline. Keep the choice
  // local to this device session; recordings and team defaults are unchanged.
  Status configure_imu_depth(Engine& engine, RotationSession& rotation, const std::string& axes, double height) {
    std::lock_guard<std::mutex> route(route_mutex_);
    if (active_) return Status::failure("请先结束调试录制");
    if (height != 0) {
      if (!(height >= 0.1 && height <= 3)) return Status::failure("镜头离地高度应在 0.1 到 3 米之间");
      if (axes.empty() || axes.find_first_not_of("+-xyzXYZ, ") != std::string::npos)
        return Status::failure("请按实物填写 IMU 三轴在相机中的方向");
      const auto config = parse_config("imu.axes_in_camera = " + axes, engine.config(), false);
      if (!config) return Status::failure(config.error());
      const auto result = rotation.configure_text(format_config(config.value()));
      if (!result) return result;
    }
    imu_height_m_ = height;
    engine.reset_stream();  // Invalidate both a queued frame and any old in-flight result.
    return Status::success();
  }

  void reset_imu_grid(Engine& engine) {
    std::lock_guard<std::mutex> route(route_mutex_);
    if (imu_height_m_ != 0) engine.reset_stream();
  }

  Status frame(Engine& engine, const FrameBundle& frame, RotationSession* rotation = nullptr) {
    std::lock_guard<std::mutex> route(route_mutex_);
    if (active_) {
      recorder_->write_frame(frame);
      return Status::success();
    }
    if (imu_height_m_ == 0) return engine.submit_frame(frame);
    ImuDepthInput input;
    input.camera_height_m = imu_height_m_;
    if (rotation) input.pose = rotation->estimate(frame.depth.frame_id, frame.depth.capture_time_ns);
    return engine.submit_frame(frame, input);
  }

  void imu_notify(ImuInput& imu, const uint8_t* data, size_t size, int64_t received_ns) {
    std::lock_guard<std::mutex> route(route_mutex_);
    if (active_) recorder_->write_imu_notify(data, size, received_ns);
    else imu.push(data, size, received_ns);
  }

  Status start_imu(ImuInput& imu, ImuAdapter::SampleCallback on_sample = {}) {
    std::lock_guard<std::mutex> route(route_mutex_);
    on_sample_ = std::move(on_sample);
    return imu.start(on_sample_);
  }
  void stop_imu(ImuInput& imu) {
    std::lock_guard<std::mutex> route(route_mutex_);
    imu.stop();
  }
  std::string latest_imu(const ImuInput& imu) const {
    std::lock_guard<std::mutex> route(route_mutex_);
    return active_ ? "IMU 原始通知录制中" : imu.latest_text();
  }
  bool active() const { return active_.load(); }
  RecorderStats stats() const { return recorder_->stats(); }

  std::string stats_json() const {
    const auto stats = this->stats();
    std::ostringstream out;
    out << "{\"active\":" << (active_ ? "true" : "false")
        << ",\"frames_written\":" << stats.frames_written
        << ",\"imu_notifies_written\":" << stats.imu_notifies_written
        << ",\"frames_dropped\":" << stats.frames_dropped
        << ",\"imu_notifies_dropped\":" << stats.imu_notifies_dropped
        << ",\"bytes_written\":" << stats.bytes_written << '}';
    return out.str();
  }

 private:
  double imu_height_m_ = 0;
  ImuAdapter::SampleCallback on_sample_;
  std::unique_ptr<Recorder> recorder_ = make_recorder();
  mutable std::mutex route_mutex_;
  std::mutex control_mutex_;
  std::atomic<bool> active_{false};
};
}  // namespace lingtouch
