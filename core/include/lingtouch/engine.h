// 给 App 外壳调用的门面：安卓经 JNI、鸿蒙经 Node-API 都只调这一层。
//
// 数据流：外壳（或 cs30_libusb）按启动表执行控制请求，把 IN 响应交给 on_startup_response；
// 收到等时传输后按批调用 push_iso_transfer → 拆帧 → 后台线程算 9×6 栅格 → latest_grid()。
// 后台线程只保留最新一帧：上一帧还没算完时新帧替换旧帧（计入 frames_dropped_busy）。
#pragma once
#include "lingtouch/find.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "lingtouch/config.h"
#include "lingtouch/perception/cs30_protocol.h"
#include "lingtouch/perception/uvc_frame_assembler.h"
#include "lingtouch/result.h"
#include "lingtouch/tactile.h"
#include "lingtouch/types.h"

namespace lingtouch {

class DepthPipeline;

struct EngineStats {
  AssemblerStats assembler;
  uint64_t transfers = 0;
  uint64_t frames_processed = 0;
  uint64_t frames_dropped_busy = 0;
  double last_process_ms = 0;
  uint64_t color_frames = 0;      // 带一张完整 JPEG 的复合帧
  uint64_t color_bad = 0;         // 复合帧里 JPEG 长度或头尾不对
  uint64_t last_color_bytes = 0;  // 最近一张 JPEG 的字节数
};

// 同一 USB 复合帧里的一对：彩色 JPEG（640×480）和原始深度
struct ColorPair {
  uint64_t frame_id = 0;
  int64_t capture_time_ns = 0;
  std::vector<uint8_t> jpeg;
  std::vector<uint16_t> depth_mm;  // 640×480，毫米
};

class Engine {
 public:
  explicit Engine(const Config& config, bool process_live_grid = true);
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  const Config& config() const { return config_; }

  // ---- CS30 启动序列（表来自 perception/cs30/startup_sequence.json）
  static size_t startup_step_count();
  static const cs30::Step& startup_step(size_t index);
  // 寻物时开彩色：下次开流用"深度+彩色"启动表。要在开流前设；开流中改不生效，得停流重开。
  void set_color_enabled(bool enabled);
  bool color_enabled() const;
  // 当前设置下的第 index 步（外壳执行启动表时用这个，不用上面的静态版本）
  const cs30::Step& active_startup_step(size_t index) const;
  Status on_startup_response(size_t step_index, const uint8_t* data, size_t size);
  // 启动序列跑完后调用：从收到的标定 blob 解出 640×480 深度内参
  Status finish_startup(bool require_rgb = false);
  std::string device_summary() const;

  // ---- 内参（主机测试、以后换真标定都走这里）
  Status set_intrinsics(const CameraIntrinsics& intrinsics);
  Status set_calibration_blob(const uint8_t* blob, size_t size);
  std::optional<CameraIntrinsics> intrinsics() const;

  // ---- 收包：一个等时传输里的全部微帧一次传入
  void push_iso_transfer(const uint8_t* buffer, size_t size, const IsoPacketDesc* descs, size_t count);
  // 重新开流前调用：清掉拆了一半的帧
  void reset_stream();

  // ---- 结果
  OccupancyGrid latest_grid() const;
  bool latest_frame(DepthFrame* out) const;
  // 最近一对彩色+深度。newer_than：只要比这个帧号新的，没有就返回 false（外壳轮询用，避免重复拷贝）
  bool latest_color(ColorPair* out, uint64_t newer_than = 0) const;
  FindResult locate_find(const ColorPair& pair, const uint8_t* rgba, size_t bytes,
                         FindBox box, double cell_m, bool auto_fine, bool contact_only, int category, bool temporal, bool reset) const;
  EngineStats stats() const;

  // ---- 真机验收用：把最近一帧原始深度存成文件（640×480 uint16 小端，与 perception/cs30/reference_*.bin 同格式）；
  //      对一个帧文件同步算栅格（不影响 latest_grid），用于两个平台、电脑之间比对摘要
  Status save_latest_frame(const std::string& path) const;
  Result<OccupancyGrid> process_frame_file(const std::string& path);

  // ---- 触觉：状态 2 的表示方式必须显式传入；镜像与 ROT180 取自配置
  Result<LegacyFrame> encode_legacy(const OccupancyGrid& grid, UnknownCellPolicy policy) const;

 private:
  void on_frame(const uint8_t* data, size_t size);
  void worker_loop();

  const Config config_;
  const bool process_live_grid_;

  mutable std::mutex startup_mutex_;
  cs30::StartupCollector collector_;

  mutable std::mutex pipeline_mutex_;
  std::unique_ptr<DepthPipeline> pipeline_;
  std::optional<CameraIntrinsics> intrinsics_;

  std::mutex assembler_mutex_;
  UvcFrameAssembler assembler_;
  uint64_t next_frame_id_ = 1;

  std::mutex pending_mutex_;
  std::condition_variable pending_cv_;
  bool pending_ready_ = false;
  bool stopping_ = false;
  DepthFrame pending_;

  std::atomic<bool> color_enabled_{false};
  mutable std::mutex color_mutex_;
  mutable std::mutex find_mutex_;
  ObjectFinder finder_;
  ColorPair color_;

  mutable std::mutex result_mutex_;
  OccupancyGrid latest_grid_;
  DepthFrame latest_frame_;
  bool has_frame_ = false;
  EngineStats stats_;

  std::thread worker_;
};

}  // namespace lingtouch
