#pragma once

#include <atomic>
#include <mutex>
#include <sstream>

#include "imu_input.h"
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

  Status frame(Engine& engine, const FrameBundle& frame) {
    std::lock_guard<std::mutex> route(route_mutex_);
    if (active_) {
      recorder_->write_frame(frame);
      return Status::success();
    }
    return engine.submit_frame(frame);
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
  ImuAdapter::SampleCallback on_sample_;
  std::unique_ptr<Recorder> recorder_ = make_recorder();
  mutable std::mutex route_mutex_;
  std::mutex control_mutex_;
  std::atomic<bool> active_{false};
};
}  // namespace lingtouch
