#include "android_usb_transport.h"
#include <libusb.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <optional>
#include <thread>
#include <utility>

namespace lingtouch {
namespace {
thread_local std::string* usb_log=nullptr;
void LIBUSB_CALL capture_log(libusb_context*,libusb_log_level level,const char* message) noexcept {
  if(!usb_log || !message || level>LIBUSB_LOG_LEVEL_WARNING)return;
  try {
    if(usb_log->size()>=1020)return;
    if(!usb_log->empty())*usb_log+=" | ";
    usb_log->append(message,std::min(std::strlen(message),1024-usb_log->size()));
    for(auto& c:*usb_log)if(c=='\n' || c=='\r')c=' ';
  } catch(...) {}
}
struct CallLog {
  std::string text;std::string* previous=usb_log;
  CallLog(){usb_log=&text;}~CallLog(){usb_log=previous;}
};
CameraStatus usb_status(const std::string& operation,int error) {
  if(error>=0)return {};
  CameraCode code=CameraCode::kIoError;
  if(error==LIBUSB_ERROR_ACCESS)code=CameraCode::kPermissionDenied;
  if(error==LIBUSB_ERROR_NO_DEVICE)code=CameraCode::kDisconnected;
  if(error==LIBUSB_ERROR_NOT_SUPPORTED)code=CameraCode::kUnsupportedProfile;
  return {code,operation+"："+libusb_error_name(error)+" ("+std::to_string(error)+")"+
      (usb_log && !usb_log->empty()?"；"+*usb_log:"")};
}
}
struct AndroidUsbTransport::Impl {
  static std::mutex orphan_mutex;
  static std::shared_ptr<Impl> orphan;
  struct Slot {
    Impl* owner=nullptr;libusb_transfer* transfer=nullptr;
    std::vector<uint8_t> bytes;std::vector<IsoPacketDesc> packets;
    bool in_flight=false;uint64_t epoch=0;
    ~Slot(){if(transfer)libusb_free_transfer(transfer);}
  };
  struct Batch {
    std::vector<uint8_t> bytes;std::array<IsoPacketDesc,128> packets{};
    size_t size=0,count=0;
  };
  static constexpr size_t capacity=32;
  AndroidUsbHost host;
  libusb_context* context=nullptr;libusb_device_handle* device=nullptr;
  bool host_open=false;
  std::vector<int> claimed;std::vector<std::unique_ptr<Slot>> slots;
  mutable std::mutex io_mutex;std::condition_variable drained;
  bool submitting=false,events_running=false,exited=true,abandoned=false,cleaning=false,timed_out=false;
  size_t pending=0;std::atomic<uint64_t> next_epoch{0};
  std::mutex delivery;
  mutable std::mutex queue_mutex;std::condition_variable queued;
  std::array<Batch,capacity> queue;
  size_t head=0,count=0,peak=0;uint64_t overflows=0,queue_epoch=0,delivery_epoch=0;
  bool accepting=false,shutting_down=false;
  std::optional<CameraStatus> queued_error;
  PacketSink sink;EventSink error;std::thread receiver;
  explicit Impl(AndroidUsbHost h):host(std::move(h)),receiver([this]{receive_loop();}){}
  ~Impl(){
    {std::lock_guard<std::mutex> lock(queue_mutex);shutting_down=true;}
    queued.notify_all();if(receiver.joinable())receiver.join();
  }
  bool fenced(){std::lock_guard<std::mutex> lock(io_mutex);return !submitting && (pending || !exited);}
  void set_delivery(uint64_t epoch,PacketSink packets,EventSink events,size_t bytes=0){
    // Barrier before destroying CaptureSession/JNI/Engine callback owners.
    std::lock_guard<std::mutex> barrier(delivery);std::lock_guard<std::mutex> lock(queue_mutex);
    delivery_epoch=queue_epoch=epoch;sink=std::move(packets);error=std::move(events);
    accepting=bool(sink)||bool(error);head=count=0;queued_error.reset();
    if(accepting){for(auto& batch:queue)batch.bytes.resize(bytes);peak=0;overflows=0;}
  }
  bool push(Slot& slot){
    std::lock_guard<std::mutex> lock(queue_mutex);
    if(!accepting || slot.epoch!=queue_epoch)return false;
    if(count==capacity){
      ++overflows;count=0;accepting=false;
      queued_error=CameraStatus{CameraCode::kStreamInterrupted,"原生接收队列已满，停止当前会话以避免损坏图像"};
      queued.notify_one();return false;
    }
    auto& batch=queue[(head+count)%capacity];batch.size=slot.bytes.size();batch.count=slot.packets.size();
    std::memcpy(batch.bytes.data(),slot.bytes.data(),batch.size);
    std::copy(slot.packets.begin(),slot.packets.end(),batch.packets.begin());
    ++count;peak=std::max(peak,count);queued.notify_one();return true;
  }
  void push_error(uint64_t epoch,CameraStatus status){
    std::lock_guard<std::mutex> lock(queue_mutex);
    if(epoch!=queue_epoch || !accepting)return;
    accepting=false;count=0;queued_error=std::move(status);queued.notify_one();
  }
  void receive_loop(){
    Batch batch;batch.bytes.resize(128*3072);
    for(;;){
      uint64_t epoch=0;std::optional<CameraStatus> failure;
      {
        std::unique_lock<std::mutex> lock(queue_mutex);
        queued.wait(lock,[&]{return shutting_down || queued_error || count;});
        if(shutting_down)return;epoch=queue_epoch;
        if(queued_error){failure=std::move(queued_error);queued_error.reset();}
        else {
          auto& source=queue[head];batch.size=source.size;batch.count=source.count;
          std::memcpy(batch.bytes.data(),source.bytes.data(),batch.size);
          std::copy_n(source.packets.begin(),batch.count,batch.packets.begin());
          head=(head+1)%capacity;--count;
        }
      }
      std::lock_guard<std::mutex> barrier(delivery);if(epoch!=delivery_epoch)continue;
      try {
        if(failure){if(error)error(*failure);}
        else if(sink)sink(batch.bytes.data(),batch.size,batch.packets.data(),batch.count);
      } catch(...) {push_error(epoch,{CameraCode::kStreamInterrupted,"原生拼帧交付异常"});}
    }
  }
  CameraStatus release(){
    slots.clear();
    if(device){for(auto it=claimed.rbegin();it!=claimed.rend();++it)libusb_release_interface(device,*it);
      libusb_close(device);device=nullptr;}
    claimed.clear();if(context){libusb_exit(context);context=nullptr;}
    if(host_open){host.close_fd();host_open=false;}return {};
  }
  static void LIBUSB_CALL callback(libusb_transfer* transfer){
    auto& slot=*static_cast<Slot*>(transfer->user_data);auto& self=*slot.owner;bool deliver=false;
    {std::lock_guard<std::mutex> lock(self.io_mutex);deliver=self.submitting && slot.in_flight;}
    bool fatal=false;
    if(deliver){
      if(transfer->status==LIBUSB_TRANSFER_COMPLETED || transfer->status==LIBUSB_TRANSFER_TIMED_OUT){
        const bool layout=transfer->num_iso_packets==int(slot.packets.size()) && transfer->length==int(slot.bytes.size());
        if(!layout){fatal=true;self.push_error(slot.epoch,{CameraCode::kStreamInterrupted,"USB 回调包数或缓冲长度不符"});}
        else {
          const uint32_t stride=uint32_t(slot.bytes.size()/slot.packets.size());
          for(size_t i=0;i<slot.packets.size();++i){const auto& p=transfer->iso_packet_desc[i];
            const bool valid=transfer->status==LIBUSB_TRANSFER_COMPLETED && p.length==stride && p.actual_length<=stride;
            slot.packets[i]={stride,valid?p.actual_length:0,valid?int32_t(p.status):int32_t(LIBUSB_TRANSFER_ERROR)};}
          fatal=!self.push(slot);
        }
      } else if(transfer->status!=LIBUSB_TRANSFER_CANCELLED){
        fatal=true;self.push_error(slot.epoch,{transfer->status==LIBUSB_TRANSFER_NO_DEVICE?
            CameraCode::kDisconnected:CameraCode::kStreamInterrupted,"原生 FD 等时接收中断，状态 "+std::to_string(transfer->status)});
      }
    }
    CameraStatus failed;
    {
      std::lock_guard<std::mutex> lock(self.io_mutex);if(!slot.in_flight)return;
      if(self.submitting && !fatal && transfer->status!=LIBUSB_TRANSFER_CANCELLED){
        const int rc=libusb_submit_transfer(transfer);if(rc==0)return;failed=usb_status("重新提交等时接收",rc);}
      if(fatal || !failed)self.submitting=false;
      slot.in_flight=false;--self.pending;self.drained.notify_all();
    }
    if(!failed)self.push_error(slot.epoch,failed);
  }
};
std::mutex AndroidUsbTransport::Impl::orphan_mutex;
std::shared_ptr<AndroidUsbTransport::Impl> AndroidUsbTransport::Impl::orphan;
AndroidUsbTransport::AndroidUsbTransport(AndroidUsbHost host):impl_(std::make_shared<Impl>(std::move(host))){}
AndroidUsbTransport::~AndroidUsbTransport(){
  if(!close()){auto s=impl_;std::lock_guard<std::mutex> gate(Impl::orphan_mutex);Impl::orphan=s;
    std::lock_guard<std::mutex> lock(s->io_mutex);s->abandoned=true;}
}
CameraStatus AndroidUsbTransport::enumerate(std::vector<CameraUsbDevice>& out){return impl_->host.enumerate(out);}
CameraStatus AndroidUsbTransport::open(const std::string& id){
  auto& s=*impl_;CallLog log;std::shared_ptr<Impl> old;
  {
    std::lock_guard<std::mutex> gate(Impl::orphan_mutex);old=Impl::orphan;
    if(old){std::lock_guard<std::mutex> lock(old->io_mutex);
      if(old->pending || !old->exited || old->cleaning)return {CameraCode::kInvalidState,"旧 USB 请求尚未结束，禁止创建第二个接收队列"};
      old->cleaning=true;}
  }
  if(old){old->release();{std::lock_guard<std::mutex> lock(old->io_mutex);old->cleaning=false;}
    std::lock_guard<std::mutex> gate(Impl::orphan_mutex);if(Impl::orphan==old)Impl::orphan.reset();}
  if(s.host_open || s.device)return {CameraCode::kInvalidState,"上一次 USB 连接尚未关闭"};
  int fd=-1;auto status=s.host.open_fd(id,fd);if(!status)return status;s.host_open=true;
  if(fd<0){close();return {CameraCode::kOpenFailed,"系统没有提供有效 USB 连接"};}
  libusb_init_option options[3]{};options[0].option=LIBUSB_OPTION_NO_DEVICE_DISCOVERY;
  options[1].option=LIBUSB_OPTION_LOG_LEVEL;options[1].value.ival=LIBUSB_LOG_LEVEL_WARNING;
  options[2].option=LIBUSB_OPTION_LOG_CB;options[2].value.log_cbval=capture_log;
  int rc=libusb_init_context(&s.context,options,3);
  if(rc<0){auto failure=usb_status("初始化 Android USB 库",rc);close();return failure;}
  log.text.clear();rc=libusb_wrap_sys_device(s.context,intptr_t(fd),&s.device);
  if(rc<0){auto failure=usb_status("接管 Android 授权 FD",rc);close();return failure;}
  libusb_set_auto_detach_kernel_driver(s.device,0); // Java force-claim owns driver handoff.
  libusb_device_descriptor descriptor{};rc=libusb_get_device_descriptor(libusb_get_device(s.device),&descriptor);
  if(rc<0){auto failure=usb_status("读取 USB 描述符",rc);close();return failure;}
  if(descriptor.idVendor!=cs30::kVendorId || descriptor.idProduct!=cs30::kProductId){close();return {CameraCode::kOpenFailed,"授权 USB 描述符不是 CS30"};}
  const int speed=libusb_get_device_speed(libusb_get_device(s.device));
  if(speed!=LIBUSB_SPEED_UNKNOWN && speed<LIBUSB_SPEED_HIGH){close();return {CameraCode::kOpenFailed,"CS30 需要 USB 高速主机连接，请检查 OTG、线材和供电"};}
  if(s.host.log)s.host.log("通道：Android 授权 FD + libusb；速度代码 "+std::to_string(speed));return {};
}
CameraStatus AndroidUsbTransport::claim(int id){
  CallLog log;auto& s=*impl_;if(!s.device)return {CameraCode::kInvalidState,"USB 尚未打开"};
  if(s.fenced())return {CameraCode::kInvalidState,"旧 USB 请求尚未结束"};
  if(std::find(s.claimed.begin(),s.claimed.end(),id)!=s.claimed.end())return {};
  const int rc=libusb_claim_interface(s.device,id);if(rc==0)s.claimed.push_back(id);
  return usb_status("接管 USB 接口 "+std::to_string(id),rc);
}
CameraStatus AndroidUsbTransport::set_alt(int id,int alt){
  CallLog log;auto& s=*impl_;if(!s.device)return {CameraCode::kInvalidState,"USB 尚未打开"};
  if(s.fenced())return {CameraCode::kInvalidState,"旧 USB 请求尚未结束，禁止切换接口"};
  if(alt==0 && std::find(s.claimed.begin(),s.claimed.end(),id)==s.claimed.end())return {};
  return usb_status("设置 USB alternate",libusb_set_interface_alt_setting(s.device,id,alt));
}
CameraStatus AndroidUsbTransport::control(const CameraUsbControl& request,std::vector<uint8_t>& out){
  CallLog log;auto& s=*impl_;if(!s.device)return {CameraCode::kInvalidState,"USB 尚未打开"};
  if(s.fenced())return {CameraCode::kInvalidState,"旧 USB 请求尚未结束，禁止控制请求"};
  const bool in=(request.request_type&0x80)!=0;
  if(!in && request.data.size()!=request.length)return {CameraCode::kIoError,"控制请求长度不匹配"};
  auto data=in?std::vector<uint8_t>(request.length):request.data;
  const int n=libusb_control_transfer(s.device,request.request_type,request.request,request.value,request.index,data.data(),request.length,request.timeout_ms);
  if(n<0)return usb_status("USB 控制请求 "+std::to_string(request.value),n);
  if(n>request.length || (!in && n!=request.length) || (in && n==0 && request.length))return {CameraCode::kIoError,"USB 控制请求返回长度异常"};
  out.clear();if(in){data.resize(size_t(n));out=std::move(data);}return {};
}
CameraStatus AndroidUsbTransport::start_iso(const CameraIsoConfig& c,PacketSink sink,EventSink error){
  CallLog log;auto s=impl_;
  if(!s->device || !s->slots.empty() || s->fenced())return {CameraCode::kInvalidState,"旧 USB 接收尚未结束"};
  if(!c.transfers || c.transfers>32 || !c.packets || c.packets>128 || !c.packet_bytes || c.packet_bytes>3072)return {CameraCode::kStartFailed,"USB 接收参数不正确"};
  if(libusb_get_max_iso_packet_size(libusb_get_device(s->device),c.endpoint)<int(c.packet_bytes))return {CameraCode::kUnsupportedProfile,"等时端点容量不足"};
  uint32_t packets=std::min(c.packets,8u);
  for(;;){
    const auto epoch=++s->next_epoch;s->set_delivery(epoch,sink,error,size_t(packets)*c.packet_bytes);
    if(s->host.log)s->host.log("USB 每请求 "+std::to_string(packets*c.packet_bytes)+" B（"+std::to_string(packets)+" 包），并行 "+std::to_string(c.transfers));
    for(uint32_t i=0;i<c.transfers;++i){
      auto slot=std::make_unique<Impl::Slot>();slot->owner=s.get();slot->epoch=epoch;
      slot->bytes.resize(size_t(packets)*c.packet_bytes);slot->packets.resize(packets);slot->transfer=libusb_alloc_transfer(int(packets));
      if(!slot->transfer){stop_iso();return {CameraCode::kStartFailed,"无法分配等时请求"};}
      libusb_fill_iso_transfer(slot->transfer,s->device,c.endpoint,slot->bytes.data(),int(slot->bytes.size()),int(packets),Impl::callback,slot.get(),c.timeout_ms);
      libusb_set_iso_packet_lengths(slot->transfer,c.packet_bytes);s->slots.push_back(std::move(slot));
    }
    {std::lock_guard<std::mutex> lock(s->io_mutex);s->events_running=true;s->exited=false;s->timed_out=false;}
    try {std::thread([s]{
      CallLog event_log;
      for(;;){
        {std::lock_guard<std::mutex> lock(s->io_mutex);if(!s->events_running || (s->abandoned && !s->pending))break;}
        event_log.text.clear();
        timeval wait{0,100000};const int rc=libusb_handle_events_timeout_completed(s->context,&wait,nullptr);
        if(rc<0 && rc!=LIBUSB_ERROR_INTERRUPTED){
          bool notify=false;{std::lock_guard<std::mutex> lock(s->io_mutex);notify=s->submitting;s->submitting=false;}
          if(notify)s->push_error(s->next_epoch.load(),usb_status("原生 USB 事件循环",rc));
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
      }
      bool orphan=false;{std::lock_guard<std::mutex> lock(s->io_mutex);s->exited=true;orphan=s->abandoned;s->cleaning=orphan;s->drained.notify_all();}
      if(orphan){s->release();{std::lock_guard<std::mutex> lock(s->io_mutex);s->cleaning=false;}
        std::lock_guard<std::mutex> gate(Impl::orphan_mutex);if(Impl::orphan==s)Impl::orphan.reset();}
    }).detach();} catch(...){
      {std::lock_guard<std::mutex> lock(s->io_mutex);s->events_running=false;s->exited=true;}
      stop_iso();return {CameraCode::kStartFailed,"无法启动 USB 事件线程"};
    }
    int rc=0;{std::lock_guard<std::mutex> lock(s->io_mutex);s->submitting=true;
      for(auto& slot:s->slots){slot->in_flight=true;++s->pending;rc=libusb_submit_transfer(slot->transfer);
        if(rc<0){slot->in_flight=false;--s->pending;s->submitting=false;break;}}}
    if(rc==0)return {};
    const auto failed=usb_status("提交等时接收",rc);const auto stopped=stop_iso();if(!stopped)return stopped;
    if(packets==1 || (rc!=LIBUSB_ERROR_IO && rc!=LIBUSB_ERROR_NO_MEM))return failed;
    packets=std::max(1u,packets/2);
  }
}
CameraStatus AndroidUsbTransport::stop_iso(){
  auto s=impl_;s->set_delivery(++s->next_epoch,{},{});
  std::unique_lock<std::mutex> lock(s->io_mutex);s->submitting=false;
  if(s->timed_out && s->pending)return {CameraCode::kIoError,"旧 USB 取消仍未完成，连接和缓冲已保留"};
  for(const auto& slot:s->slots)if(slot->in_flight)libusb_cancel_transfer(slot->transfer);
  if(!s->drained.wait_for(lock,std::chrono::seconds(3),[&]{return s->pending==0;})){
    s->timed_out=true;return {CameraCode::kIoError,"USB 取消等待超时，旧连接和在途缓冲已隔离"};}
  s->events_running=false;if(s->context)libusb_interrupt_event_handler(s->context);
  if(!s->drained.wait_for(lock,std::chrono::seconds(1),[&]{return s->exited;}))return {CameraCode::kIoError,"USB 事件循环尚未结束，禁止重开连接"};
  s->slots.clear();s->timed_out=false;return {};
}
CameraStatus AndroidUsbTransport::close(){auto status=stop_iso();if(!status)return status;return impl_->release();}
std::string AndroidUsbTransport::diagnostics() const {
  auto s=impl_;std::lock_guard<std::mutex> lock(s->queue_mutex);
  return "Android 授权 FD；原生接收队列 "+std::to_string(s->count)+"/32，峰值 "+std::to_string(s->peak)+"，溢出 "+std::to_string(s->overflows);
}
} // namespace lingtouch
