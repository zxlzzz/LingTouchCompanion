#pragma once

#include <fstream>
#include <cmath>
#include <iomanip>
#include <locale>
#include <mutex>
#include "lingtouch/camera_rotation.h"

namespace lingtouch {
// 手机联调会话。锁内写日志，数据量仅 IMU 数值和旋转结果，不写图像。
// 文件写入错误会停止记录并显示错误；结束记录才报告成功。
class RotationSession {
 public:
  Status configure(const CameraRotationConfig& c) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto result=estimator_->configure(c);
    if (result) { config_=c; event("configured"); write_config(); }
    return result;
  }
  void reset(const char* reason) {
    std::lock_guard<std::mutex> lock(mutex_);
    estimator_->reset(); last_frame_time_=0; event(reason);
  }
  void push(const ImuSample& sample) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto result=estimator_->push(sample);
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
    const auto result=estimator_->set_reference(now);
    if (result && log_.is_open()) log_<<"{\"type\":\"reference\",\"time_ns\":"<<now<<"}\n";
    return result;
  }
  std::string snapshot(uint64_t id,int64_t capture,int64_t now,bool streaming) {
    std::lock_guard<std::mutex> lock(mutex_);
    // 停流/旧帧不展示旧角度。帧与样本均由 native steady_clock 取时。
    if (!streaming || id==0 || capture<=0 || capture>now || (config_ && now-capture>config_->max_frame_age_ns))
      return "{\"status\":\"no_recent_frame\",\"angles\":null,\"rotation\":null}";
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
    log_<<"{\"type\":\"session\",\"schema\":1,\"source\":\"harmony_live\","
          "\"base_commit\":\"0fcec23530a64930d4c1edf0669a568faa1b916f\","
          "\"clock\":\"native_steady_clock_ns\",\"frame_time\":\"host_assembly_complete\","
          "\"frame_sampling\":\"latest_capture_polled_200ms_not_all_frames\","
          "\"hardware_acceptance\":\"not_evaluated\"}\n";
    write_config(); last_frame_time_=0;
    estimator_->reset(); event("log_start_reference_cleared");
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
  std::mutex mutex_;
  std::unique_ptr<CameraRotationEstimator> estimator_=make_camera_rotation_estimator();
  std::optional<CameraRotationConfig> config_;
  std::ofstream log_;
  int64_t last_frame_time_=0;
};
inline RotationSession& harmony_rotation() {
  static RotationSession session;
  return session;
}
} // namespace lingtouch
