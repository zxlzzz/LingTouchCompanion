#include "lingtouch/engine.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <utility>

#include "lingtouch/perception/cs30_calibration.h"
#include "lingtouch/perception/pipeline.h"
#include "monotonic_time.h"

namespace lingtouch {
namespace {

void size_frame(DepthFrame* f) {
  f->width = cs30::kWidth;
  f->height = cs30::kHeight;
  f->depth_mm.assign(static_cast<size_t>(cs30::kWidth) * cs30::kHeight, 0);
}

}  // namespace

Engine::Engine(const Config& config, bool process_live_grid)
    : config_(config),
      process_live_grid_(process_live_grid),
      pipeline_(std::make_unique<DepthPipeline>(config)),
      assembler_(cs30::kFrameBytes, cs30::kRgbdFrameBytes, [this](const uint8_t* data, size_t size) { on_frame(data, size); }) {
  size_frame(&pending_);
  if (process_live_grid_) worker_ = std::thread([this] { worker_loop(); });
}

Engine::~Engine() {
  {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    stopping_ = true;
  }
  pending_cv_.notify_all();
  if (worker_.joinable()) worker_.join();
}

size_t Engine::startup_step_count() { return cs30::startup_step_count(); }

const cs30::Step& Engine::startup_step(size_t index) { return cs30::startup_steps()[index]; }

void Engine::set_color_enabled(bool enabled) { color_enabled_.store(enabled); }

bool Engine::color_enabled() const { return color_enabled_.load(); }

const cs30::Step& Engine::active_startup_step(size_t index) const {
  return cs30::startup_steps(color_enabled_.load())[index];
}

Status Engine::on_startup_response(size_t step_index, const uint8_t* data, size_t size) {
  std::lock_guard<std::mutex> lock(startup_mutex_);
  return collector_.on_response(step_index, data, size);
}

Status Engine::finish_startup(bool require_rgb) {
  cs30::DeviceInfo info;
  {
    std::lock_guard<std::mutex> lock(startup_mutex_);
    info = collector_.info();
  }
  std::string problems;
  for (int which = 0; which < 2; ++which) {
    if (!info.calibration_complete[which]) {
      problems += "标定 " + std::to_string(which) + " 没收全；";
      continue;
    }
    Result<cs30::Calibration> cal =
        cs30::decode_calibration(info.calibration[which].data(), info.calibration[which].size());
    if (!cal) {
      problems += "标定 " + std::to_string(which) + "：" + cal.error() + "；";
      continue;
    }
    if (cal.value().depth.width == cs30::kWidth && cal.value().depth.height == cs30::kHeight) {
      if (require_rgb && !cal.value().has_rgb) {
        problems += "标定 " + std::to_string(which) + " 缺少彩色配准参数；";
        continue;
      }
      return set_calibration_blob(info.calibration[which].data(), info.calibration[which].size());
    }
    problems += "标定 " + std::to_string(which) + " 是 " + std::to_string(cal.value().depth.width) + "×" +
                std::to_string(cal.value().depth.height) + "；";
  }
  return Status::failure((require_rgb ? "没有可用的 640×480 相机标定：" :
                                        "没有可用的 640×480 深度内参：") + problems);
}

std::string Engine::device_summary() const {
  cs30::DeviceInfo info;
  {
    std::lock_guard<std::mutex> lock(startup_mutex_);
    info = collector_.info();
  }
  std::string s = "子型号 " + cs30::printable(info.subtype) + "；固件 " + cs30::printable(info.firmware) + "；序列号 " +
                  cs30::printable(info.serial) + "；标定 0 " + std::to_string(info.calibration[0].size()) + " 字节" +
                  (info.calibration_complete[0] ? "" : "（未收全）") + "；标定 1 " +
                  std::to_string(info.calibration[1].size()) + " 字节" +
                  (info.calibration_complete[1] ? "" : "（未收全）");
  std::optional<CameraIntrinsics> in = intrinsics();
  s += in ? "；内参 " + in->id : "；内参 未设定";
  return s;
}

Status Engine::set_intrinsics(const CameraIntrinsics& intrinsics) {
  std::lock_guard<std::mutex> lock(pipeline_mutex_);
  Status s = pipeline_->set_intrinsics(intrinsics);
  if (s) intrinsics_ = intrinsics;
  return s;
}

Status Engine::set_calibration_blob(const uint8_t* blob, size_t size) {
  Result<cs30::Calibration> cal = cs30::decode_calibration(blob, size);
  if (!cal) return Status::failure(cal.error());
  {
    std::lock_guard<std::mutex> lock(find_mutex_);
    if (cal.value().has_rgb) {
      auto s = finder_.set_calibration(cal.value());
      if (!s) return s;
    }
  }
  return set_intrinsics(cal.value().depth);
}

FindResult Engine::locate_find(const ColorPair& pair, const uint8_t* rgba, size_t bytes,
                             FindBox box, double cell_m, bool auto_fine, bool contact_only, int category, bool temporal, bool reset) const {
  std::lock_guard<std::mutex> lock(find_mutex_);
  if (reset) finder_.reset_shape();
  return finder_.locate(pair.depth_mm, rgba, bytes, box, config_, cell_m, auto_fine, contact_only, category, temporal);
}

std::optional<CameraIntrinsics> Engine::intrinsics() const {
  std::lock_guard<std::mutex> lock(pipeline_mutex_);
  return intrinsics_;
}

void Engine::push_iso_transfer(const uint8_t* buffer, size_t size, const IsoPacketDesc* descs, size_t count) {
  std::lock_guard<std::mutex> lock(assembler_mutex_);
  assembler_.push_transfer(buffer, size, descs, count);
  std::lock_guard<std::mutex> result(result_mutex_);
  ++stats_.transfers;
  stats_.assembler = assembler_.stats();
}

void Engine::reset_stream() {
  {
    std::lock_guard<std::mutex> lock(startup_mutex_);
    collector_.reset();
  }
  std::lock_guard<std::mutex> lock(assembler_mutex_);
  assembler_.reset();
  std::lock_guard<std::mutex> color(color_mutex_);
  color_ = ColorPair{};
}

// 在 assembler_mutex_ 内被调用。加锁顺序：assembler → pending → color → result。
// size 是 614400（只有深度）或 921609（深度+彩色复合帧）；两种的前 614400 字节都是深度。
void Engine::on_frame(const uint8_t* data, size_t size) {
  std::lock_guard<std::mutex> lock(pending_mutex_);
  if (pending_ready_) {
    std::lock_guard<std::mutex> result(result_mutex_);
    ++stats_.frames_dropped_busy;
  }
  const size_t n = cs30::kFrameBytes / 2;
  uint16_t* out = pending_.depth_mm.data();
  for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint16_t>(data[2 * i] | (data[2 * i + 1] << 8));  // 小端
  pending_.frame_id = next_frame_id_++;
  pending_.capture_time_ns = monotonic_time_ns();
  if (size == cs30::kRgbdFrameBytes) {
    const uint8_t* jpeg = nullptr;
    size_t jpeg_size = 0;
    const bool ok = cs30::find_color_jpeg(data, size, &jpeg, &jpeg_size);
    if (ok) {
      std::lock_guard<std::mutex> color(color_mutex_);
      color_.frame_id = pending_.frame_id;
      color_.capture_time_ns = pending_.capture_time_ns;
      color_.jpeg.assign(jpeg, jpeg + jpeg_size);
      color_.depth_mm = pending_.depth_mm;
    }
    std::lock_guard<std::mutex> result(result_mutex_);
    if (ok) {
      ++stats_.color_frames;
      stats_.last_color_bytes = jpeg_size;
    } else {
      ++stats_.color_bad;
    }
  }
  if (process_live_grid_) {
    pending_ready_ = true;
    pending_cv_.notify_one();
  }
}

void Engine::worker_loop() {
  DepthFrame frame;
  size_frame(&frame);
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(pending_mutex_);
      pending_cv_.wait(lock, [this] { return pending_ready_ || stopping_; });
      if (stopping_) return;
      std::swap(frame, pending_);
      pending_ready_ = false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    OccupancyGrid grid;
    {
      std::lock_guard<std::mutex> lock(pipeline_mutex_);
      frame.intrinsics_id = intrinsics_ ? intrinsics_->id : std::string();
      grid = pipeline_->process(frame);
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::lock_guard<std::mutex> lock(result_mutex_);
    latest_grid_ = grid;
    latest_frame_ = frame;
    has_frame_ = true;
    ++stats_.frames_processed;
    stats_.last_process_ms = ms;
  }
}

OccupancyGrid Engine::latest_grid() const {
  std::lock_guard<std::mutex> lock(result_mutex_);
  return latest_grid_;
}

bool Engine::latest_frame(DepthFrame* out) const {
  std::lock_guard<std::mutex> lock(result_mutex_);
  if (!has_frame_) return false;
  *out = latest_frame_;
  return true;
}

bool Engine::latest_color(ColorPair* out, uint64_t newer_than) const {
  std::lock_guard<std::mutex> lock(color_mutex_);
  if (color_.frame_id == 0 || color_.frame_id <= newer_than) return false;
  *out = color_;
  return true;
}

EngineStats Engine::stats() const {
  std::lock_guard<std::mutex> lock(result_mutex_);
  return stats_;
}

Status Engine::save_latest_frame(const std::string& path) const {
  DepthFrame f;
  if (!latest_frame(&f)) return Status::failure("还没有收到帧");
  std::ofstream out(path, std::ios::binary);
  if (!out) return Status::failure("打不开文件：" + path);
  for (uint16_t v : f.depth_mm) {
    const char b[2] = {static_cast<char>(v & 0xff), static_cast<char>(v >> 8)};
    out.write(b, 2);
  }
  return out ? Status::success() : Status::failure("写文件失败：" + path);
}

Result<OccupancyGrid> Engine::process_frame_file(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return Result<OccupancyGrid>::failure("打不开文件：" + path);
  const std::vector<uint8_t> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (raw.size() != cs30::kFrameBytes)
    return Result<OccupancyGrid>::failure("帧文件应为 614400 字节，实际 " + std::to_string(raw.size()));
  DepthFrame f;
  size_frame(&f);
  for (size_t i = 0; i < f.depth_mm.size(); ++i) f.depth_mm[i] = static_cast<uint16_t>(raw[2 * i] | (raw[2 * i + 1] << 8));
  std::lock_guard<std::mutex> lock(pipeline_mutex_);
  if (!intrinsics_) return Result<OccupancyGrid>::failure("没有可用内参");
  // 用一条独立的流水线，不动后台线程正在用的那条
  DepthPipeline pipeline(config_);
  Status s = pipeline.set_intrinsics(*intrinsics_);
  if (!s) return Result<OccupancyGrid>::failure(s.message);
  f.intrinsics_id = intrinsics_->id;
  return Result<OccupancyGrid>::success(pipeline.process(f));
}

Result<LegacyFrame> Engine::encode_legacy(const OccupancyGrid& grid, UnknownCellPolicy policy) const {
  if (grid.status == GridStatus::kNoFrame || grid.status == GridStatus::kNoCalibration)
    return Result<LegacyFrame>::failure(std::string("没有可用的栅格（") + grid_status_name(grid.status) + "），不发帧");
  return encode_legacy_frame(grid.cells, policy,
                             LegacyBoardLayout{config_.tactile.mirror_left_right, config_.tactile.module_rot180});
}

}  // namespace lingtouch
