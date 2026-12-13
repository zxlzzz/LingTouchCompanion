#pragma once

#include <deque>
#include <fstream>
#include "lingtouch/config.h"
#include <cmath>
#include <iomanip>
#include <locale>
#include <mutex>
#include <sstream>
#include "lingtouch/camera_rotation.h"

namespace lingtouch {
// 手机联调会话。锁内写日志，数据量仅 IMU 数值和旋转结果，不写图像。
// 文件写入错误会停止记录并显示错误；结束记录才报告成功。
class RotationSession {
 public:
  explicit RotationSession(const char* source = "host_test") : source_(source) {}

  Status configure_text(const std::string& text) {
    const auto parsed = parse_config(text, Config{}, true);
    if (!parsed) return Status::failure(parsed.error());
    const auto& axes = parsed.value().imu.axes_in_camera;
    if (!axes) return Status::failure("请在全局参数中设置 imu.axes_in_camera");
    CameraRotationConfig c;
    c.camera_from_imu.fill(0);
    for (size_t col = 0; col < axes->size(); ++col) {
      const int axis = (*axes)[col];
      c.camera_from_imu[3 * (std::abs(axis) - 1) + col] = axis > 0 ? 1 : -1;
    }
    return configure(c);
  }

  // Lens level, camera right horizontal. Gravity fixes tilt; signed axes fix heading.
  Status level_reference(int64_t now) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!mount_) return Status::failure("请检查 imu.axes_in_camera");
    if (stationary_.size() < 5 || now < stationary_.back().time_ns ||
        now - stationary_.back().time_ns > mount_->max_bracket_ns ||
        now - stationary_.front().time_ns > 1000000000)
      return Status::failure("请保持镜头水平静止，等待新 IMU 数据后重试");
    std::array<double,3> down{}, right{}, forward{};
    for (const auto& sample : stationary_) {
      for (size_t i=0; i<3; ++i) down[i] -= sample.accel_g[i];
    }
    const auto normalize = [](std::array<double,3>& v) {
      const double norm = std::hypot(v[0], v[1], v[2]);
      if (!(norm > 0.1)) return false;
      for (auto& value : v) value /= norm;
      return true;
    };
    if (!normalize(down)) return Status::failure("无有效重力方向");
    const auto& axes = mount_->camera_from_imu;
    const double vertical = axes[0]*down[0] + axes[1]*down[1] + axes[2]*down[2];
    for (size_t i=0;i<3;++i) right[i] = axes[i] - vertical*down[i];
    if (!normalize(right)) return Status::failure("请检查 IMU 安装轴并保持相机水平");
    CameraRotationConfig corrected = *mount_;
    for (size_t i=0;i<3;++i) {
      forward[i] = right[(i+1)%3]*down[(i+2)%3] - right[(i+2)%3]*down[(i+1)%3];
      corrected.camera_from_imu[i] = right[i];
      corrected.camera_from_imu[3+i] = down[i];
      corrected.camera_from_imu[6+i] = forward[i];
    }
    const Status result = estimator_->configure(corrected);
    if (!result) return result;
    config_ = corrected;
    for (const auto& sample : stationary_) estimator_->push(sample);
    write_config();
    return reference_locked(stationary_.back().time_ns);
  }

  Status configure(const CameraRotationConfig& c) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto result=estimator_->configure(c);
    if (result) { config_=c; mount_=c; stationary_.clear(); event("configured"); write_config(); }
    return result;
  }
  void reset(const char* reason) {
    std::lock_guard<std::mutex> lock(mutex_);
    estimator_->reset(); stationary_.clear(); last_frame_time_=0; event(reason);
  }
  void push(const ImuSample& sample) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto result=estimator_->push(sample);
    if (result) {
      const auto& g = sample.accel_g;
      const auto& w = sample.gyro_dps;
      const double norm = std::hypot(g[0],g[1],g[2]);
      if (norm >= 0.9 && norm <= 1.1 && std::hypot(w[0],w[1],w[2]) < 3.0) {
        if (!stationary_.empty() && stationary_.back().time_ns == sample.time_ns) stationary_.pop_back();
        stationary_.push_back(sample);
        if (stationary_.size() > 5) stationary_.pop_front();
      } else {
        stationary_.clear();
      }
    }
    if (log_.is_open()) {
      log_<<"{\"type\":\"imu\",\"time_ns\":"<<sample.time_ns<<",\"accepted\":"<<(result?"true":"false");
      write_array("euler_deg",sample.euler_deg); write_array("accel_g",sample.accel_g);
      write_array("gyro_dps",sample.gyro_dps);
      log_<<",\"has_quat\":"<<(sample.has_quat?"true":"false");
      if(sample.has_quat) write_array("quat",sample.quat);
      log_<<"}\n";
    }
  }
  Status reference(int64_t now) {
    std::lock_guard<std::mutex> lock(mutex_);
    return reference_locked(now);
  }
 private:
  Status reference_locked(int64_t now) {
    const auto result=estimator_->set_reference(now);
    if (result && log_.is_open()) log_<<"{\"type\":\"reference\",\"time_ns\":"<<now<<"}\n";
    return result;
  }
 public:
  // Typed estimate for live perception. Keep UI polling and diagnostic logging independent.
  CameraRotationEstimate estimate(uint64_t id, int64_t capture) {
    std::lock_guard<std::mutex> lock(mutex_);
    return estimator_->estimate(id, capture);
  }
  std::string snapshot(uint64_t id,int64_t capture,int64_t now,bool streaming) {
    std::lock_guard<std::mutex> lock(mutex_);
    // 停流/旧帧不展示旧角度。帧与样本均由 native steady_clock 取时。
    const char* reason = nullptr;
    if (!streaming) reason = "not_receiving";
    else if (id == 0) reason = "missing_frame_id";
    else if (capture <= 0) reason = "missing_capture_time";
    else if (capture > now) reason = "capture_time_in_future";
    else if (config_ && now-capture > config_->max_frame_age_ns) reason = "frame_too_old";
    if (reason) {
      std::ostringstream out;
      out.imbue(std::locale::classic());
      out << "{\"status\":\"no_recent_frame\",\"reason\":\"" << reason
          << "\",\"frame_id\":" << id << ",\"capture_time_ns\":" << capture
          << ",\"poll_time_ns\":" << now << ",\"receiving\":" << (streaming ? "true" : "false")
          << ",\"frame_age_ms\":" << (capture > 0 ? double(now-capture)/1e6 : -1)
          << ",\"angles\":null,\"rotation\":null}";
      const auto json = out.str();
      if (log_.is_open() && (last_frame_diagnostic_ns_ == 0 || now-last_frame_diagnostic_ns_ >= 1000000000)) {
        log_ << "{\"type\":\"frame_diagnostic\",\"estimate\":" << json << "}\n";
        last_frame_diagnostic_ns_ = now;
      }
      return json;
    }
    auto e=estimator_->estimate(id,capture);
    const std::string json=camera_rotation_json(e);
    if (log_.is_open() && capture!=last_frame_time_) {
      log_<<"{\"type\":\"rotation\",\"poll_time_ns\":"<<now<<",\"estimate\":"<<json<<"}\n";
      last_frame_time_=capture;
    }
    return json;
  }
  Status start_log(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (log_.is_open()) return Status::failure("正在记录，请先结束记录");
    log_.clear(); log_.open(path,std::ios::out|std::ios::trunc);
    if (!log_) return Status::failure("无法创建日志文件");
    log_.imbue(std::locale::classic()); log_<<std::setprecision(17);
    log_<<"{\"type\":\"session\",\"schema\":1,\"source\":\""<<source_<<"\","
          "\"clock\":\"native_steady_clock_ns\",\"frame_time\":\"host_assembly_complete\","
          "\"frame_sampling\":\"latest_capture_polled_200ms_not_all_frames\","
          "\"hardware_acceptance\":\"not_evaluated\"}\n";
    write_config(); last_frame_time_=0; last_frame_diagnostic_ns_=0;
    estimator_->reset(); stationary_.clear(); event("log_start_reference_cleared");
    return Status::success();
  }
  Status stop_log() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!log_.is_open()) return Status::failure("尚未开始记录");
    event("log_stopped"); log_.flush(); const bool ok=static_cast<bool>(log_);
    log_.close();
    return ok && !log_.fail() ? Status::success() : Status::failure("日志写入失败，文件可能不完整");
  }
  bool log_ok() {
    std::lock_guard<std::mutex> lock(mutex_);
    return !log_.is_open() || static_cast<bool>(log_);
  }
 private:
  template<size_t N> void write_array(const char* name,const std::array<double,N>& a) {
    log_<<",\""<<name<<"\":[";
    for(size_t i=0;i<N;++i) {
      if(i) log_<<',';
      if(std::isfinite(a[i])) log_<<a[i]; else log_<<"null";
    }
    log_<<']';
  }
  void write_config() {
    if (!log_.is_open()) return;
    log_<<"{\"type\":\"config\",\"configured\":"<<(config_?"true":"false");
    if(config_) {
      write_array("camera_from_imu",config_->camera_from_imu);
      log_<<",\"max_nearest_ns\":"<<config_->max_nearest_ns<<",\"max_bracket_ns\":"<<config_->max_bracket_ns
          <<",\"capacity\":"<<config_->capacity<<",\"max_frame_age_ns\":"<<config_->max_frame_age_ns;
    }
    log_<<"}\n";
  }
  void event(const char* reason) { if(log_.is_open()) log_<<"{\"type\":\"event\",\"name\":\""<<reason<<"\"}\n"; }
  std::string source_;
  std::optional<CameraRotationConfig> mount_;
  std::deque<ImuSample> stationary_;
  std::mutex mutex_;
  std::unique_ptr<CameraRotationEstimator> estimator_=make_camera_rotation_estimator();
  std::optional<CameraRotationConfig> config_;
  std::ofstream log_;
  int64_t last_frame_time_=0;
  int64_t last_frame_diagnostic_ns_=0;
};
} // namespace lingtouch
