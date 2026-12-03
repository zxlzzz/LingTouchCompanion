#include "lingtouch/recording.h"
#include "lingtouch/config.h"
#include <chrono>
#include <cstdlib>
#include <thread>

int main(int argc,char** argv) {
  if(argc!=2)return 2;
  auto config=lingtouch::default_config();if(!config)return 3;
  auto recorder=lingtouch::make_recorder();
  if(!recorder->start(argv[1],lingtouch::format_config(config.value()),"abrupt-exit recovery test"))return 4;
  lingtouch::FrameBundle frame;
  frame.depth.width=32;frame.depth.height=24;frame.depth.depth_mm.assign(32*24,1500);
  auto cal=std::make_shared<lingtouch::CameraCalibration>();
  cal->depth.width=32;cal->depth.height=24;cal->depth.fx=25;cal->depth.fy=25;
  cal->depth.cx=15.5;cal->depth.cy=11.5;cal->depth.id="crash-test-calibration";
  frame.calibration=cal;
  const uint8_t packet[20]={0x55,0x61,0,0,0,0,0,8,0,0,0,0,0,0,0,0,0,0,0,0};
  for(uint64_t sequence=1;sequence<=10000;++sequence){
    frame.depth.frame_id=sequence;frame.depth.capture_time_ns=static_cast<int64_t>(sequence*2);
    recorder->write_frame(frame);
    recorder->write_imu_notify(packet,sizeof(packet),static_cast<int64_t>(sequence*2+1));
    const auto stats=recorder->stats();
    if(stats.frames_written>=3 && stats.imu_notifies_written>=3)std::_Exit(0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return 5;
}
