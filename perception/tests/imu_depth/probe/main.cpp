#include "lingtouch/camera_rotation.h"
#include "apps/common/rotation_session.h"
#include <iostream>
#include <vector>
using namespace lingtouch;
int main(int argc, char** argv) {
  if (argc==2 && std::string(argv[1])=="--revision") {
    std::cout<<LINGTOUCH_REVIEW_REVISION;return 0;
  }
  int mode;
  if (!(std::cin>>mode)) return 2;
  CameraRotationConfig config;
  for(auto& x:config.camera_from_imu)std::cin>>x;
  if(mode==0) {
    auto estimator=make_camera_rotation_estimator();
    if(!estimator->configure(config))return 3;
    ImuSample first,second;first.has_quat=second.has_quat=true;
    first.time_ns=1'000'000'000;second.time_ns=1'010'000'000;
    for(auto& x:first.quat)std::cin>>x;
    for(auto& x:second.quat)std::cin>>x;
    if(!estimator->push(first) || !estimator->set_reference(first.time_ns) || !estimator->push(second))return 4;
    std::cout<<camera_rotation_json(estimator->estimate(1,second.time_ns));
  } else {
    RotationSession session;
    if(!session.configure(config))return 5;
    int count;std::cin>>count;
    int64_t last=0;
    for(int i=0;i<count;++i) {
      ImuSample sample;std::cin>>sample.time_ns;
      for(auto& x:sample.euler_deg)std::cin>>x;
      for(auto& x:sample.accel_g)std::cin>>x;
      for(auto& x:sample.gyro_dps)std::cin>>x;
      last=sample.time_ns;session.push(sample);
    }
    const auto reference=session.level_reference(last);
    ImuSample next;next.time_ns=last+100'000'000;
    for(auto& x:next.euler_deg)std::cin>>x;
    session.push(next);
    std::cout<<"{\"reference_ok\":"<<(reference?"true":"false")<<",\"estimate\":"
      <<session.snapshot(1,next.time_ns,next.time_ns,true)<<"}";
  }
}
