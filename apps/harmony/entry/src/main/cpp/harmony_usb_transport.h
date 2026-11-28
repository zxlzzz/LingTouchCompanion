#pragma once
#include "lingtouch/perception/cs30_capture.h"
#include <atomic>
#include <array>
#include <optional>

namespace lingtouch {
// Keep the four platform command IDs stable; streaming is native FD only.
enum class HarmonyUsbOperation { kEnumerate=0, kOpen=1, kClose=7, kGetFd=8 };
struct HarmonyUsbCommand {
  uint64_t request_id=0;
  HarmonyUsbOperation operation=HarmonyUsbOperation::kEnumerate;
  std::string device_id;
  // CLOSE proof: set only after native transfers/event loop/local fd release.
  bool native_released=false;
  bool device_removed=false;
};
struct HarmonyUsbReply {
  std::vector<CameraUsbDevice> devices;
  std::vector<uint8_t> data;
  int fd=-1; // Borrowed from the system pipe; never close this descriptor here.
};
// execute() is called only on a native worker; dispatch runs on ArkTS through a
// Node-API threadsafe function. complete() runs on ArkTS; FD callbacks enqueue
// native packets directly, without crossing the ArkTS/system-service boundary.
class HarmonyUsbBridge {
 public:
  using Dispatcher=std::function<bool(const HarmonyUsbCommand&)>;
  HarmonyUsbBridge();
  ~HarmonyUsbBridge();
  void set_dispatcher(Dispatcher dispatcher);
  CameraStatus execute(HarmonyUsbCommand command,HarmonyUsbReply& reply);
  void complete(uint64_t request_id,CameraStatus status,HarmonyUsbReply reply);
  void abort();
  uint64_t reserve_epoch(){return next_epoch_.fetch_add(1);}
  void set_sinks(uint64_t epoch,CameraUsbTransport::PacketSink packets,CameraUsbTransport::EventSink events,
                 size_t transfer_bytes=128*3072);
  void push_packets(uint64_t epoch,const uint8_t*,size_t,const IsoPacketDesc*,size_t);
  void push_event(uint64_t epoch,const CameraStatus&);
  std::string receive_diagnostics() const;
 private:
  std::mutex mutex_;
  std::condition_variable ready_;
  Dispatcher dispatcher_;
  uint64_t next_id_=1;
  std::atomic<uint64_t> next_epoch_{1};
  uint64_t waiting_id_=0;
  bool done_=false;
  bool aborted_=false;
  bool timed_out_=false;
  CameraStatus result_;
  HarmonyUsbReply reply_;
  std::mutex delivery_;
  uint64_t epoch_=0;
  CameraUsbTransport::PacketSink packets_;
  CameraUsbTransport::EventSink events_;
  // The native FD callback copies one small transfer, never assembles a frame.
  // A fixed pool bounds memory and preserves receive order on one worker.
  static constexpr size_t kQueueCapacity=32;
  struct Batch {
    std::vector<uint8_t> bytes;
    std::array<IsoPacketDesc,128> descs{};
    size_t size=0,count=0;
  };
  std::array<Batch,kQueueCapacity> queue_;
  mutable std::mutex queue_mutex_;
  std::condition_variable queued_;
  std::thread receiver_;
  size_t head_=0,queued_count_=0,high_water_=0,transfer_bytes_=0;
  uint64_t queued_epoch_=0,overflows_=0;
  bool accepting_=false,shutting_down_=false;
  std::optional<CameraStatus> queued_event_;
  void receive_loop();
};
} // namespace lingtouch
