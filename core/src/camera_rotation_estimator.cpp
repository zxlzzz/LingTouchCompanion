#include "lingtouch/camera_rotation.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <iomanip>
#include <locale>
#include <mutex>
#include <sstream>

namespace lingtouch {
namespace {
using Quat = std::array<double, 4>;
using Mat = std::array<double, 9>;
constexpr double kRad = 3.14159265358979323846 / 180.0;

Quat multiply(const Quat& a, const Quat& b) {
  return {{a[0]*b[0]-a[1]*b[1]-a[2]*b[2]-a[3]*b[3],
           a[0]*b[1]+a[1]*b[0]+a[2]*b[3]-a[3]*b[2],
           a[0]*b[2]-a[1]*b[3]+a[2]*b[0]+a[3]*b[1],
           a[0]*b[3]+a[1]*b[2]-a[2]*b[1]+a[3]*b[0]}};
}

bool normalize(Quat& q) {
  double scale = 0;
  for (double x : q) { if (!std::isfinite(x)) return false; scale = std::max(scale, std::abs(x)); }
  if (scale < 1e-12) return false;
  double n = 0;
  for (double& x : q) { x /= scale; n += x*x; }
  n = std::sqrt(n);
  for (double& x : q) x /= n;
  return true;
}

bool orientation(const ImuSample& s, Quat& q) {
  if (s.has_quat) { q = s.quat; return normalize(q); }
  for (double a : s.euler_deg) if (!std::isfinite(a) || std::abs(a) > 180.001) return false;
  const double r = s.euler_deg[0]*kRad/2, p = s.euler_deg[1]*kRad/2, y = s.euler_deg[2]*kRad/2;
  q = multiply(multiply({{std::cos(y),0,0,std::sin(y)}}, {{std::cos(p),0,std::sin(p),0}}),
               {{std::cos(r),std::sin(r),0,0}});
  return normalize(q);
}

Quat slerp(Quat a, Quat b, double t) {
  double dot = 0;
  for (size_t i=0;i<4;++i) dot += a[i]*b[i];
  if (dot < 0) { for (double& x : b) x = -x; dot = -dot; }
  dot = std::clamp(dot, 0.0, 1.0);
  double u = 1-t, v = t;
  if (dot < 0.9995) {
    const double theta = std::acos(dot), den = std::sin(theta);
    u = std::sin((1-t)*theta)/den; v = std::sin(t*theta)/den;
  }
  Quat out{};
  for (size_t i=0;i<4;++i) out[i] = u*a[i]+v*b[i];
  normalize(out);
  return out;
}

Mat matrix(const Quat& q) {
  const double w=q[0], x=q[1], y=q[2], z=q[3];
  return {{1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w),
           2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w),
           2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)}};
}
Mat transpose(const Mat& a) {
  return {{a[0],a[3],a[6],a[1],a[4],a[7],a[2],a[5],a[8]}};
}
Mat product(const Mat& a, const Mat& b) {
  Mat out{};
  for (size_t i=0;i<3;++i) for (size_t j=0;j<3;++j)
    for (size_t k=0;k<3;++k) out[3*i+j] += a[3*i+k]*b[3*k+j];
  return out;
}
bool valid_mount(const Mat& m) {
  for (double x:m) if (!std::isfinite(x) || std::abs(x)>1.000001) return false;
  const Mat identity = product(m, transpose(m));
  for (size_t i=0;i<9;++i) if (std::abs(identity[i]-(i%4==0 ? 1.0 : 0.0))>1e-6) return false;
  const double det=m[0]*(m[4]*m[8]-m[5]*m[7])-m[1]*(m[3]*m[8]-m[5]*m[6])+m[2]*(m[3]*m[7]-m[4]*m[6]);
  return std::abs(det-1)<1e-6;
}

struct TimedQuat { int64_t time; Quat q; };
class Estimator final : public CameraRotationEstimator {
 public:
  Status configure(const CameraRotationConfig& c) override {
    if (!valid_mount(c.camera_from_imu) || c.max_nearest_ns<=0 || c.max_bracket_ns<=0 ||
        c.max_nearest_ns>1'000'000'000 || c.max_bracket_ns>1'000'000'000 || c.capacity<2 || c.capacity>100000 || c.max_frame_age_ns<=0 || c.max_frame_age_ns>10'000'000'000)
      return Status::failure("安装矩阵须为 det=+1 的正交矩阵；时间门槛须在 (0,1s]，容量 2..100000");
    std::lock_guard<std::mutex> lock(mutex_);
    config_=c; configured_=true; clear();
    return Status::success();
  }
  void reset() override { std::lock_guard<std::mutex> lock(mutex_); clear(); }
  Status push(const ImuSample& s) override {
    Quat q;
    if (s.time_ns<=0 || !orientation(s,q)) return Status::failure("IMU 时间或姿态非法");
    std::lock_guard<std::mutex> lock(mutex_);
    if (!configured_) return Status::failure("安装方向尚未配置");
    if (!samples_.empty() && s.time_ns<samples_.back().time) return Status::failure("IMU 时间倒退");
    if (!samples_.empty() && s.time_ns==samples_.back().time) samples_.back().q=q;
    else samples_.push_back({s.time_ns,q});
    while (samples_.size()>config_.capacity) samples_.pop_front();
    return Status::success();
  }
  Status set_reference(int64_t t) override {
    std::lock_guard<std::mutex> lock(mutex_);
    CameraRotationEstimate e; Quat q;
    const auto code = aligned(t,q,e);
    if (code!=CameraRotationCode::kOk) return Status::failure(camera_rotation_code_name(code));
    reference_=q; reference_time_=t;
    return Status::success();
  }
  CameraRotationEstimate estimate(uint64_t id, int64_t t) const override {
    std::lock_guard<std::mutex> lock(mutex_);
    CameraRotationEstimate e; e.frame_id=id; e.capture_time_ns=t; e.reference_time_ns=reference_time_;
    Quat q; e.code=aligned(t,q,e);
    if (e.code!=CameraRotationCode::kOk) return e;
    if (!reference_) { e.code=CameraRotationCode::kNoReference; return e; }
    const auto& ref=*reference_;
    const Quat delta=multiply({{ref[0],-ref[1],-ref[2],-ref[3]}},q);
    const Mat r=product(product(config_.camera_from_imu,matrix(delta)),transpose(config_.camera_from_imu));
    e.reference_from_camera=r;
    e.pitch_down_deg=std::asin(std::clamp(r[5],-1.0,1.0))/kRad;
    e.euler_valid=std::abs(r[5])<1-1e-8;
    if (e.euler_valid) {
      e.yaw_right_deg=std::atan2(r[2],r[8])/kRad;
      e.roll_clockwise_deg=std::atan2(r[3],r[4])/kRad;
    }
    return e;
  }
 private:
  void clear() { samples_.clear(); reference_.reset(); reference_time_=0; }
  CameraRotationCode aligned(int64_t t, Quat& q, CameraRotationEstimate& e) const {
    if (!configured_) return CameraRotationCode::kNotConfigured;
    if (t<=0) return CameraRotationCode::kInvalidTime;
    if (samples_.empty()) return CameraRotationCode::kNoImu;
    auto after=std::lower_bound(samples_.begin(),samples_.end(),t,
                                [](const TimedQuat& s,int64_t time){return s.time<time;});
    if (after!=samples_.end() && after->time==t) {
      q=after->q; e.imu_before_ns=e.imu_after_ns=t; return CameraRotationCode::kOk;
    }
    if (after!=samples_.begin()) e.imu_before_ns=std::prev(after)->time;
    if (after!=samples_.end()) e.imu_after_ns=after->time;
    const TimedQuat* nearest=nullptr;
    if (after==samples_.begin()) nearest=&*after;
    else if (after==samples_.end()) nearest=&samples_.back();
    else nearest=(t-std::prev(after)->time <= after->time-t) ? &*std::prev(after) : &*after;
    e.nearest_delta_ns=nearest->time-t;
    if (after!=samples_.begin() && after!=samples_.end()) {
      const auto& before=*std::prev(after);
      const int64_t gap=after->time-before.time;
      // 不跨长断流插值，即使某一端离目标很近也返回不匹配。
      if (gap>config_.max_bracket_ns) return CameraRotationCode::kTimeMismatch;
      q=slerp(before.q,after->q,static_cast<double>(t-before.time)/gap);
      e.interpolated=true; return CameraRotationCode::kOk;
    }
    if (std::abs(e.nearest_delta_ns)>config_.max_nearest_ns) return CameraRotationCode::kTimeMismatch;
    q=nearest->q; return CameraRotationCode::kOk;
  }
  mutable std::mutex mutex_;
  CameraRotationConfig config_;
  bool configured_=false;
  std::deque<TimedQuat> samples_;
  std::optional<Quat> reference_;
  int64_t reference_time_=0;
};
} // namespace

std::unique_ptr<CameraRotationEstimator> make_camera_rotation_estimator() { return std::make_unique<Estimator>(); }
const char* camera_rotation_code_name(CameraRotationCode c) {
  switch(c) {
    case CameraRotationCode::kOk: return "ok";
    case CameraRotationCode::kNotConfigured: return "not_configured";
    case CameraRotationCode::kNoImu: return "no_imu";
    case CameraRotationCode::kNoReference: return "no_reference";
    case CameraRotationCode::kInvalidTime: return "invalid_time";
    case CameraRotationCode::kTimeMismatch: return "time_mismatch";
  }
  return "unknown";
}
std::string camera_rotation_json(const CameraRotationEstimate& e) {
  std::ostringstream out; out.imbue(std::locale::classic()); out << std::setprecision(12);
  out << "{\"status\":\"" << camera_rotation_code_name(e.code) << "\",\"frame_id\":" << e.frame_id
      << ",\"capture_time_ns\":" << e.capture_time_ns << ",\"reference_time_ns\":" << e.reference_time_ns
      << ",\"imu_before_ns\":" << e.imu_before_ns << ",\"imu_after_ns\":" << e.imu_after_ns
      << ",\"nearest_delta_ns\":" << e.nearest_delta_ns << ",\"interpolated\":" << (e.interpolated?"true":"false")
      << ",\"euler_valid\":" << (e.euler_valid?"true":"false") << ",\"rotation\":";
  if(e.code==CameraRotationCode::kOk) {
    out << '[';
    for(size_t i=0;i<9;++i) { if(i)out<<','; out<<e.reference_from_camera[i]; }
    out << ']';
  } else out << "null";
  out << ",\"angles\":";
  if(e.code==CameraRotationCode::kOk && e.euler_valid)
    out << "{\"yaw_right_deg\":"<<e.yaw_right_deg<<",\"pitch_down_deg\":"<<e.pitch_down_deg
        <<",\"roll_clockwise_deg\":"<<e.roll_clockwise_deg<<'}';
  else out<<"null";
  return out.str()+"}";
}
} // namespace lingtouch
