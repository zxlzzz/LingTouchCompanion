// 调试录制和回放：手机上把相机帧和 IMU 原始数据原样存下来，拿到电脑上按原来的顺序回放。
// 录的时候不跑算法，只存数据。回放交出的东西和真机上算法收到的一样：
//   相机帧 → Engine::process_frame()（engine.h）或直接交给各感知模块；
//   IMU 字节 → make_wit_ble_imu_adapter() 的 push_notify()，重新解析（解析改了，旧录像照样能用）。
//
// 用的一方（App，鸿蒙、安卓两端都做；调试模式里的一个开关）：
//   打开：recorder = make_recorder(); recorder->start(目录, format_config(engine.config()), 备注);
//   相机：在相机驱动构造时传的帧回调里（现在调 engine->submit_frame 的那一处）调 write_frame(frame)；
//   IMU：每收到一次 BLE 通知（现在调 ImuInput::push 的那一处）调 write_imu_notify，参数原样传；
//   关闭：recorder->stop()。界面上显示 stats()，让录的人看到录了多少、丢了没有。
//   相机和 IMU 接了哪个录哪个；只有一路时另一路就是空的，不算错。
// 电脑上用的一方：
//   auto r = open_recording(目录); 当时的参数用 parse_config(r.value()->info().config_text, Config{}, true) 还原；
//   RecordedItem item; while (r.value()->next(item) 成功且为 true) { 按 item.kind 分别交出去 }
//
// 实现的一方：写 make_recorder() 和 open_recording()，放 core/src/。文件格式自己定，要求：
//   - 每一帧、每一条通知都存；回放交出的内容与写入时逐字节相同（FrameBundle 的深度、彩色 JPEG、
//     标定、frame_id、时间戳全部保留；IMU 的字节和收到时刻保留）。
//   - write_* 可能在相机、BLE 各自的线程上调，不能阻塞调用线程（不能拖慢取流）；写盘放后台。
//     写不过来时可以丢，但必须计进 stats()，不能悄悄丢。
//   - App 崩溃、拔线、没电时，已经写下去的部分要能读出来。
//   - 一段录像就是一个目录，整个拉到电脑上就能读（hdc file recv / adb pull）。
//   - open_recording 只用标准 C++，电脑上能编，不依赖鸿蒙/安卓。
//   - 电脑上要有一个现成的命令行入口（可以给 perception/native/tools/lt_frame_tool 加子命令）：
//     对一段录像逐帧跑完整流程，打印每帧栅格摘要和 IMU 解析结果。
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "lingtouch/modules.h"
#include "lingtouch/result.h"

namespace lingtouch {

struct RecorderStats {
  uint64_t frames_written = 0;
  uint64_t imu_notifies_written = 0;
  uint64_t frames_dropped = 0;        // 写不过来丢掉的
  uint64_t imu_notifies_dropped = 0;
  uint64_t bytes_written = 0;
};

class Recorder {
 public:
  virtual ~Recorder() = default;
  // dir：这段录像的目录，App 在自己能写的存储里取一个新名字（如按开始时刻命名），不存在由实现创建；
  //      已存在且不为空时报错，不覆盖。
  // config_text：当时的参数，App 传 format_config(engine.config())（即"显示当前参数"那段文本）。
  // note：录的人写的备注（场景、装法有什么变化），可以为空。
  virtual Status start(const std::string& dir, const std::string& config_text, const std::string& note) = 0;
  // 任意线程可调，不阻塞。没 start 或已 stop 时忽略。
  virtual void write_frame(const FrameBundle& frame) = 0;
  // 参数与 ImuAdapter::push_notify 相同：通知原始字节和收到时刻（主机单调时钟，与相机帧同一个钟）。
  virtual void write_imu_notify(const uint8_t* data, size_t size, int64_t host_time_ns) = 0;
  virtual RecorderStats stats() const = 0;
  // 把排队的数据写完再返回；返回后这段录像完整可读。
  virtual Status stop() = 0;
};

std::unique_ptr<Recorder> make_recorder();

struct RecordingInfo {
  std::string config_text;
  std::string note;
};

struct RecordedItem {
  enum class Kind { kFrame, kImuNotify };
  Kind kind = Kind::kFrame;
  // 排序用的时刻：相机帧 = frame.depth.capture_time_ns；IMU = 收到通知的时刻。
  int64_t time_ns = 0;
  FrameBundle frame;                 // kind == kFrame 时有效
  std::vector<uint8_t> imu_notify;   // kind == kImuNotify 时有效，就是当时那一次通知的原始字节
};

class RecordingReader {
 public:
  virtual ~RecordingReader() = default;
  virtual const RecordingInfo& info() const = 0;
  // 两路合在一起按 time_ns 从小到大交出下一条（同一时刻先帧后 IMU）。
  // 成功返回 true 并填好 item；读完返回 false；文件损坏返回失败并说明在哪。
  virtual Result<bool> next(RecordedItem& item) = 0;
};

Result<std::unique_ptr<RecordingReader>> open_recording(const std::string& dir);

}  // namespace lingtouch
