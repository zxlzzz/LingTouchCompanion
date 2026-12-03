#include "lingtouch/recording.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace lingtouch {
namespace {
namespace fs = std::filesystem;
constexpr size_t kMaxPayload = 64 * 1024 * 1024;
constexpr size_t kMaxMetadata = 16 * 1024 * 1024;
constexpr size_t kMaxQueuedBytes = 64 * 1024 * 1024;
constexpr size_t kMaxQueuedItems = 4096;
constexpr size_t kRecordHeader = 32;
constexpr char kFileMagic[] = "LTRCD001";
constexpr char kCommitMagic[] = "LTCM0001";

// v1 is little endian: file magic, metadata length/CRC, two length-prefixed
// strings; then records with a 32-byte header, payload and 8-byte commit marker.
// Headers carry kind, timestamp, length and both CRCs. A missing final commit
// is recoverable; a complete record with a bad CRC is reported as corruption.

uint32_t crc32(const uint8_t* bytes, size_t size) {
  static const auto table = [] {
    std::array<uint32_t, 256> values{};
    for (uint32_t i = 0; i < values.size(); ++i) {
      uint32_t value = i;
      for (int bit = 0; bit < 8; ++bit) value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0u);
      values[i] = value;
    }
    return values;
  }();
  uint32_t value = 0xffffffffu;
  for (size_t i = 0; i < size; ++i) value = table[(value ^ bytes[i]) & 255] ^ (value >> 8);
  return value ^ 0xffffffffu;
}

struct Encoder {
  std::vector<uint8_t> bytes;
  void integer(uint64_t value, size_t width) {
    for (size_t i = 0; i < width; ++i) bytes.push_back(static_cast<uint8_t>(value >> (8 * i)));
  }
  void raw(const void* data, size_t size) {
    if (size == 0) return;
    const auto* begin = static_cast<const uint8_t*>(data);
    bytes.insert(bytes.end(), begin, begin + size);
  }
  void text(const std::string& value) {
    if (value.size() > kMaxMetadata) throw std::runtime_error("recording string exceeds format limit");
    integer(value.size(), 4);
    raw(value.data(), value.size());
  }
  void real(double value) {
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559, "IEEE binary64 required");
    uint64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    integer(bits, 8);
  }
};

struct Decoder {
  const std::vector<uint8_t>& bytes;
  size_t position = 0;
  void require(size_t count) const {
    if (count > bytes.size() - position) throw std::runtime_error("truncated field");
  }
  uint64_t integer(size_t width) {
    require(width);
    uint64_t value = 0;
    for (size_t i = 0; i < width; ++i) value |= uint64_t(bytes[position++]) << (8 * i);
    return value;
  }
  int integer32() {
    const uint32_t bits = static_cast<uint32_t>(integer(4));
    int32_t value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  }
  bool flag() {
    const auto value = integer(1);
    if (value > 1) throw std::runtime_error("invalid presence flag");
    return value != 0;
  }
  std::string text() {
    const auto size = integer(4);
    if (size > kMaxMetadata) throw std::runtime_error("string exceeds format limit");
    require(static_cast<size_t>(size));
    const std::string value(reinterpret_cast<const char*>(bytes.data() + position), static_cast<size_t>(size));
    position += static_cast<size_t>(size);
    return value;
  }
  double real() {
    const uint64_t bits = integer(8);
    double value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  }
  void finish() const {
    if (position != bytes.size()) throw std::runtime_error("unexpected trailing fields");
  }
};

void encode_intrinsics(Encoder& out, const CameraIntrinsics& value) {
  out.integer(static_cast<uint32_t>(value.width), 4);
  out.integer(static_cast<uint32_t>(value.height), 4);
  for (double number : {value.fx, value.fy, value.cx, value.cy, value.k1, value.k2, value.k3, value.p1, value.p2}) out.real(number);
  out.text(value.id);
  out.integer(value.inferred ? 1 : 0, 1);
}

CameraIntrinsics decode_intrinsics(Decoder& in) {
  CameraIntrinsics value;
  value.width = in.integer32(); value.height = in.integer32();
  for (double* number : {&value.fx, &value.fy, &value.cx, &value.cy, &value.k1, &value.k2, &value.k3, &value.p1, &value.p2})
    *number = in.real();
  value.id = in.text(); value.inferred = in.flag();
  return value;
}

std::vector<uint8_t> encode_frame(const FrameBundle& frame) {
  Encoder out;
  out.bytes.reserve(frame.depth.depth_mm.size() * 2 + (frame.color ? frame.color->jpeg.size() : 0) + 512);
  out.integer(frame.depth.frame_id, 8);
  out.integer(static_cast<uint32_t>(frame.depth.width), 4);
  out.integer(static_cast<uint32_t>(frame.depth.height), 4);
  out.text(frame.depth.intrinsics_id);
  out.integer(frame.depth.depth_mm.size(), 8);
  for (auto depth : frame.depth.depth_mm) out.integer(depth, 2);
  out.integer(frame.color ? 1 : 0, 1);
  if (frame.color) {
    out.integer(static_cast<uint32_t>(frame.color->resolution.width), 4);
    out.integer(static_cast<uint32_t>(frame.color->resolution.height), 4);
    out.integer(frame.color->jpeg.size(), 8);
    out.raw(frame.color->jpeg.data(), frame.color->jpeg.size());
  }
  out.integer(frame.calibration ? 1 : 0, 1);
  if (frame.calibration) {
    encode_intrinsics(out, frame.calibration->depth);
    out.integer(static_cast<uint8_t>(frame.calibration->depth_meaning), 1);
    out.integer(frame.calibration->color ? 1 : 0, 1);
    if (frame.calibration->color) {
      encode_intrinsics(out, frame.calibration->color->intrinsics);
      for (double value : frame.calibration->color->rgb_from_depth_rotation) out.real(value);
      for (double value : frame.calibration->color->rgb_from_depth_translation_mm) out.real(value);
    }
  }
  return std::move(out.bytes);
}

FrameBundle decode_frame(const std::vector<uint8_t>& bytes, int64_t time_ns) {
  Decoder in{bytes};
  FrameBundle frame;
  frame.depth.frame_id = in.integer(8);
  frame.depth.capture_time_ns = time_ns;
  frame.depth.width = in.integer32(); frame.depth.height = in.integer32();
  frame.depth.intrinsics_id = in.text();
  const auto depths = in.integer(8);
  if (depths > kMaxPayload / 2) throw std::runtime_error("depth vector exceeds format limit");
  in.require(static_cast<size_t>(depths) * 2);
  frame.depth.depth_mm.resize(static_cast<size_t>(depths));
  for (auto& depth : frame.depth.depth_mm) depth = static_cast<uint16_t>(in.integer(2));
  if (in.flag()) {
    CameraColorFrame color;
    color.resolution.width = in.integer32(); color.resolution.height = in.integer32();
    const auto size = in.integer(8);
    if (size > kMaxPayload) throw std::runtime_error("JPEG exceeds format limit");
    in.require(static_cast<size_t>(size));
    color.jpeg.assign(bytes.begin() + in.position, bytes.begin() + in.position + static_cast<size_t>(size));
    in.position += static_cast<size_t>(size);
    frame.color = std::move(color);
  }
  if (in.flag()) {
    auto calibration = std::make_shared<CameraCalibration>();
    calibration->depth = decode_intrinsics(in);
    calibration->depth_meaning = static_cast<DepthMeaning>(in.integer(1));
    if (in.flag()) {
      CameraColorCalibration color;
      color.intrinsics = decode_intrinsics(in);
      for (double& value : color.rgb_from_depth_rotation) value = in.real();
      for (double& value : color.rgb_from_depth_translation_mm) value = in.real();
      calibration->color = std::move(color);
    }
    frame.calibration = std::move(calibration);
  }
  in.finish();
  return frame;
}

// Estimate owned memory before copying sensor buffers. Overflow/oversize is a drop.
size_t frame_bytes(const FrameBundle& frame) {
  if (frame.depth.intrinsics_id.size()>kMaxMetadata ||
      (frame.calibration && frame.calibration->depth.id.size()>kMaxMetadata) ||
      (frame.calibration && frame.calibration->color && frame.calibration->color->intrinsics.id.size()>kMaxMetadata))
    return kMaxPayload + 1;
  size_t size = 1024;
  const auto add = [&size](size_t count) {
    if (count > kMaxPayload || size > kMaxPayload - count) return false;
    size += count;
    return true;
  };
  if (frame.depth.depth_mm.size() > kMaxPayload / 2 || !add(frame.depth.depth_mm.size() * 2) ||
      !add(frame.depth.intrinsics_id.size())) return kMaxPayload + 1;
  if (frame.color && !add(frame.color->jpeg.size())) return kMaxPayload + 1;
  if (frame.calibration) {
    if (!add(frame.calibration->depth.id.size())) return kMaxPayload + 1;
    if (frame.calibration->color && !add(frame.calibration->color->intrinsics.id.size())) return kMaxPayload + 1;
  }
  return size;
}

bool sync_file(FILE* file) {
  if (std::fflush(file) != 0) return false;
#ifdef _WIN32
  return _commit(_fileno(file)) == 0;
#else
  return fsync(fileno(file)) == 0;
#endif
}

bool write_bytes(FILE* file, const void* bytes, size_t size) {
  return size == 0 || std::fwrite(bytes, 1, size, file) == size;
}

struct Pending {
  RecordedItem item;
  size_t memory_bytes = 0;
};

struct Session {
  FILE* file = nullptr;
  fs::path lock_path;
  std::atomic<bool> running{true}, failed{false};
  std::atomic<uint64_t> frames_written{0}, imu_written{0}, frames_dropped{0}, imu_dropped{0}, bytes_written{0};
  std::atomic<size_t> queued_bytes{0};
  std::mutex mutex;
  std::condition_variable ready;
  std::deque<Pending> queue;
  std::thread worker;
  std::string error;

  void drop(RecordedItem::Kind kind) {
    if (kind == RecordedItem::Kind::kFrame) ++frames_dropped;
    else ++imu_dropped;
  }
  RecorderStats stats() const {
    return {frames_written.load(), imu_written.load(), frames_dropped.load(), imu_dropped.load(), bytes_written.load()};
  }
  void run() {
    for (;;) {
      Pending pending;
      {
        std::unique_lock<std::mutex> lock(mutex);
        ready.wait(lock, [&] { return !queue.empty() || !running.load(); });
        if (queue.empty()) break;
        pending = std::move(queue.front()); queue.pop_front();
        queued_bytes -= pending.memory_bytes;
      }
      if (failed.load()) { drop(pending.item.kind); continue; }
      try {
        const auto& item = pending.item;
        std::vector<uint8_t> payload = item.kind == RecordedItem::Kind::kFrame ? encode_frame(item.frame) : item.imu_notify;
        if (payload.size() > kMaxPayload) throw std::runtime_error("record payload exceeds format limit");
        Encoder header;
        header.raw("LTI1", 4);
        header.integer(item.kind == RecordedItem::Kind::kFrame ? 0 : 1, 4);
        header.integer(static_cast<uint64_t>(item.time_ns), 8);
        header.integer(payload.size(), 8);
        header.integer(crc32(payload.data(), payload.size()), 4);
        header.integer(crc32(header.bytes.data(), header.bytes.size()), 4);
        if (!write_bytes(file, header.bytes.data(), header.bytes.size()) ||
            !write_bytes(file, payload.data(), payload.size()) || !write_bytes(file, kCommitMagic, 8) || !sync_file(file))
          throw std::runtime_error("recording write or durable flush failed");
        bytes_written += header.bytes.size() + payload.size() + 8;
        if (item.kind == RecordedItem::Kind::kFrame) ++frames_written;
        else ++imu_written;
      } catch (const std::exception& exception) {
        error = exception.what();
        failed = true;
        drop(pending.item.kind);
      }
    }
  }
};

class FileRecorder final : public Recorder {
 public:
  ~FileRecorder() override { stop(); }

  Status start(const std::string& directory, const std::string& config, const std::string& note) override {
    std::lock_guard<std::mutex> lifecycle(lifecycle_);
    const auto previous = std::atomic_load(&session_);
    if (previous && previous->running.load()) return Status::failure("recording already started");
    if (config.size() > kMaxMetadata / 2 || note.size() > kMaxMetadata / 2 || config.size()+note.size()+8>kMaxMetadata)
      return Status::failure("recording metadata exceeds format limit");
    std::shared_ptr<Session> session;
    try {
      const auto root = fs::u8path(directory);
      if (directory.empty()) return Status::failure("recording directory is empty");
      fs::create_directories(root);
      if (!fs::is_empty(root)) return Status::failure("recording directory is not empty: " + directory);
      session = std::make_shared<Session>();
      session->lock_path = root / ".writer";
      if (!fs::create_directory(session->lock_path)) return Status::failure("recording directory is already in use");
      const auto path = root / "recording.ltrec";
#ifdef _WIN32
      session->file = _wfopen(path.c_str(), L"wb");
#else
      session->file = std::fopen(path.c_str(), "wb");
#endif
      if (!session->file) throw std::runtime_error("cannot open recording output");
      Encoder metadata;
      metadata.text(config); metadata.text(note);
      Encoder header;
      header.raw(kFileMagic, 8);
      header.integer(metadata.bytes.size(), 4);
      header.integer(crc32(metadata.bytes.data(), metadata.bytes.size()), 4);
      if (!write_bytes(session->file, header.bytes.data(), header.bytes.size()) ||
          !write_bytes(session->file, metadata.bytes.data(), metadata.bytes.size()) || !sync_file(session->file))
        throw std::runtime_error("cannot persist recording metadata");
      session->bytes_written = header.bytes.size() + metadata.bytes.size();
      session->worker = std::thread([session] { session->run(); });
      std::atomic_store(&session_, session);
      return Status::success();
    } catch (const std::exception& exception) {
      if (session) {
        if (session->file) { std::fclose(session->file); session->file = nullptr; }
        std::error_code ignored; fs::remove(session->lock_path, ignored);
      }
      return Status::failure(std::string("start recording: ") + exception.what());
    }
  }

  void write_frame(const FrameBundle& frame) override {
    const auto session = std::atomic_load(&session_);
    if (!session || !session->running.load()) return;
    const auto size = frame_bytes(frame);
    if (session->failed.load() || size > kMaxPayload || size > kMaxQueuedBytes - session->queued_bytes.load()) {
      session->drop(RecordedItem::Kind::kFrame); return;
    }
    try {
      Pending pending;
      pending.item.kind = RecordedItem::Kind::kFrame;
      pending.item.time_ns = frame.depth.capture_time_ns;
      pending.item.frame = frame;
      if (frame.calibration) pending.item.frame.calibration = std::make_shared<const CameraCalibration>(*frame.calibration);
      pending.memory_bytes = size;
      enqueue(session, std::move(pending));
    } catch (const std::exception&) { session->drop(RecordedItem::Kind::kFrame); }
  }

  void write_imu_notify(const uint8_t* data, size_t size, int64_t time_ns) override {
    const auto session = std::atomic_load(&session_);
    if (!session || !session->running.load()) return;
    if (session->failed.load() || size > kMaxPayload || (size && !data) ||
        size > kMaxQueuedBytes - session->queued_bytes.load()) {
      session->drop(RecordedItem::Kind::kImuNotify); return;
    }
    try {
      Pending pending;
      pending.item.kind = RecordedItem::Kind::kImuNotify;
      pending.item.time_ns = time_ns;
      if (size) pending.item.imu_notify.assign(data, data + size);
      pending.memory_bytes = size + sizeof(Pending);
      enqueue(session, std::move(pending));
    } catch (const std::exception&) { session->drop(RecordedItem::Kind::kImuNotify); }
  }

  RecorderStats stats() const override {
    const auto session = std::atomic_load(&session_);
    return session ? session->stats() : RecorderStats{};
  }

  Status stop() override {
    std::lock_guard<std::mutex> lifecycle(lifecycle_);
    const auto session = std::atomic_load(&session_);
    if (!session) return Status::success();
    {
      // Change the wait predicate under its mutex, so an idle writer cannot
      // miss the stop notification between checking the queue and waiting.
      std::lock_guard<std::mutex> lock(session->mutex);
      session->running = false;
    }
    session->ready.notify_all();
    if (session->worker.joinable()) session->worker.join();
    if (session->file) {
      if (std::fclose(session->file) != 0 && session->error.empty()) session->error = "close recording failed";
      session->file = nullptr;
    }
    std::error_code ignored; fs::remove(session->lock_path, ignored);
    return session->error.empty() ? Status::success() : Status::failure(session->error);
  }

 private:
  static void enqueue(const std::shared_ptr<Session>& session, Pending pending) {
    std::unique_lock<std::mutex> lock(session->mutex, std::try_to_lock);
    if (!lock.owns_lock()) { session->drop(pending.item.kind); return; }
    if (!session->running.load()) return;
    if (session->queue.size() >= kMaxQueuedItems ||
        pending.memory_bytes > kMaxQueuedBytes - session->queued_bytes.load()) {
      session->drop(pending.item.kind); return;
    }
    const auto memory = pending.memory_bytes;
    session->queue.push_back(std::move(pending));
    session->queued_bytes += memory;
    lock.unlock();
    session->ready.notify_one();
  }
  std::mutex lifecycle_;
  std::shared_ptr<Session> session_;
};

struct IndexEntry {
  RecordedItem::Kind kind;
  int64_t time_ns;
  uint64_t offset, size;
  uint32_t checksum;
};

class FileReader final : public RecordingReader {
 public:
  explicit FileReader(const fs::path& path) : stream_(path, std::ios::binary) {
    if (!stream_) throw std::runtime_error("cannot open recording.ltrec");
    stream_.seekg(0, std::ios::end);
    const auto length = stream_.tellg();
    if (length < 16) throw std::runtime_error("incomplete recording file header");
    const auto file_size = static_cast<uint64_t>(length);
    stream_.seekg(0);
    auto header = read_bytes(16);
    if (std::memcmp(header.data(), kFileMagic, 8) != 0) throw std::runtime_error("unsupported recording format");
    Decoder fields{header}; fields.position = 8;
    const auto metadata_size = fields.integer(4);
    const auto checksum = fields.integer(4);
    if (metadata_size > kMaxMetadata || metadata_size > file_size - 16) throw std::runtime_error("incomplete recording metadata");
    const auto metadata = read_bytes(static_cast<size_t>(metadata_size));
    if (crc32(metadata.data(), metadata.size()) != checksum) throw std::runtime_error("recording metadata CRC mismatch");
    Decoder contents{metadata};
    info_.config_text = contents.text(); info_.note = contents.text(); contents.finish();
    uint64_t offset = 16 + metadata_size;
    while (offset < file_size) {
      if (file_size - offset < kRecordHeader) break; // An uncommitted, truncated tail is recoverable.
      stream_.seekg(static_cast<std::streamoff>(offset));
      const auto bytes = read_bytes(kRecordHeader);
      Decoder record{bytes}; record.position = 4;
      const auto kind = record.integer(4);
      const uint64_t timestamp_bits = record.integer(8);
      int64_t timestamp; std::memcpy(&timestamp, &timestamp_bits, sizeof(timestamp));
      const auto size = record.integer(8);
      const auto payload_crc = static_cast<uint32_t>(record.integer(4));
      const auto header_crc = record.integer(4);
      if (std::memcmp(bytes.data(), "LTI1", 4) != 0 || crc32(bytes.data(), 28) != header_crc || kind > 1 || size > kMaxPayload) {
        scan_error_ = at(offset, "invalid record header"); break;
      }
      if (size + kRecordHeader + 8 > file_size - offset) break;
      stream_.seekg(static_cast<std::streamoff>(offset + kRecordHeader + size));
      const auto commit = read_bytes(8);
      if (std::memcmp(commit.data(), kCommitMagic, 8) != 0) {
        scan_error_ = at(offset, "invalid record commit marker"); break;
      }
      index_.push_back({kind == 0 ? RecordedItem::Kind::kFrame : RecordedItem::Kind::kImuNotify,
                        timestamp, offset + kRecordHeader, size, payload_crc});
      offset += kRecordHeader + size + 8;
    }
    std::stable_sort(index_.begin(), index_.end(), [](const IndexEntry& a, const IndexEntry& b) {
      if (a.time_ns != b.time_ns) return a.time_ns < b.time_ns;
      return static_cast<int>(a.kind) < static_cast<int>(b.kind);
    });
  }

  const RecordingInfo& info() const override { return info_; }

  Result<bool> next(RecordedItem& item) override {
    if (!read_error_.empty()) return Result<bool>::failure(read_error_);
    if (cursor_ == index_.size()) {
      if (!scan_error_.empty()) return Result<bool>::failure(scan_error_);
      return Result<bool>::success(false);
    }
    const auto& entry = index_[cursor_];
    try {
      stream_.clear(); stream_.seekg(static_cast<std::streamoff>(entry.offset));
      auto payload = read_bytes(static_cast<size_t>(entry.size));
      if (crc32(payload.data(), payload.size()) != entry.checksum) throw std::runtime_error("payload CRC mismatch");
      RecordedItem value;
      value.kind = entry.kind; value.time_ns = entry.time_ns;
      if (entry.kind == RecordedItem::Kind::kFrame) value.frame = decode_frame(payload, entry.time_ns);
      else value.imu_notify = std::move(payload);
      item = std::move(value);
      ++cursor_;
      return Result<bool>::success(true);
    } catch (const std::exception& exception) {
      read_error_ = at(entry.offset, exception.what());
      return Result<bool>::failure(read_error_);
    }
  }

 private:
  std::vector<uint8_t> read_bytes(size_t count) {
    std::vector<uint8_t> bytes(count);
    if (count && !stream_.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(count)))
      throw std::runtime_error("unexpected end of recording");
    return bytes;
  }
  static std::string at(uint64_t offset, const std::string& error) {
    return "recording.ltrec byte " + std::to_string(offset) + ": " + error;
  }
  std::ifstream stream_;
  RecordingInfo info_;
  std::vector<IndexEntry> index_;
  size_t cursor_ = 0;
  std::string scan_error_, read_error_;
};
}  // namespace

std::unique_ptr<Recorder> make_recorder() { return std::make_unique<FileRecorder>(); }

Result<std::unique_ptr<RecordingReader>> open_recording(const std::string& directory) {
  try {
    return Result<std::unique_ptr<RecordingReader>>::success(
        std::make_unique<FileReader>(fs::u8path(directory) / "recording.ltrec"));
  } catch (const std::exception& exception) {
    return Result<std::unique_ptr<RecordingReader>>::failure(std::string("open recording: ") + exception.what());
  }
}
}  // namespace lingtouch
