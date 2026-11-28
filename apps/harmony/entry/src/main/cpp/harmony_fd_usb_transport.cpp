#include "harmony_fd_usb_transport.h"
#include <libusb.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <thread>
#ifdef _WIN32
#include <io.h> // Host fault-injection tests; production uses POSIX fd ownership.
#else
#include <unistd.h>
#endif

namespace lingtouch {
namespace {
// Per-call, per-thread capture avoids a global camera/log owner. Only retain a
// bounded warning/error tail while synchronous initialization/control runs.
thread_local std::string* current_usb_log=nullptr;
void LIBUSB_CALL capture_usb_log(libusb_context*,libusb_log_level level,const char* message) noexcept {
  if(!current_usb_log || !message || level>LIBUSB_LOG_LEVEL_WARNING)return;
  try {
    constexpr size_t limit=1024;
    auto& log=*current_usb_log;
    if(log.size()>=limit)return;
    if(!log.empty()){
      if(log.size()+3>=limit)return;
      log+=" | ";
    }
    const size_t start=log.size();
    log.append(message,std::min(std::strlen(message),limit-log.size()));
    for(size_t i=start;i<log.size();++i)if(log[i]=='\n' || log[i]=='\r')log[i]=' ';
  } catch(...) {} // Never unwind through libusb's C logging callback.
}
struct UsbCallLog {
  std::string details;
  std::string* previous=current_usb_log;
  UsbCallLog(){current_usb_log=&details;}
  ~UsbCallLog(){current_usb_log=previous;}
};
CameraStatus usb_error(const char* operation,int error) {
  if(error>=0)return {};
  auto status=CameraStatus{error==LIBUSB_ERROR_NO_DEVICE?CameraCode::kDisconnected:
      (error==LIBUSB_ERROR_ACCESS?CameraCode::kPermissionDenied:
      (error==LIBUSB_ERROR_NOT_SUPPORTED?CameraCode::kUnsupportedProfile:CameraCode::kIoError)),
      std::string(operation)+"："+libusb_error_name(error)+" ("+std::to_string(error)+")"};
  if(current_usb_log && !current_usb_log->empty())status.message+="；"+*current_usb_log;
  return status;
}
int duplicate_fd(int fd){
  if(fd<0 || fd==88080486 || fd==88080488)return -1;
#ifdef _WIN32
  return _dup(fd);
#else
  if(fcntl(fd,F_GETFD)<0)return -1;
  return fcntl(fd,F_DUPFD_CLOEXEC,0);
#endif
}
void close_fd(int fd){
#ifdef _WIN32
  _close(fd);
#else
  ::close(fd);
#endif
}
}
struct HarmonyFdUsbTransport::Impl {
  static std::mutex orphan_mutex;
  static std::shared_ptr<Impl> orphan;
  struct Slot {
    Impl* owner=nullptr;
    libusb_transfer* transfer=nullptr;
    std::vector<uint8_t> bytes;
    std::vector<IsoPacketDesc> packets;
    bool pending=false;
    ~Slot(){if(transfer)libusb_free_transfer(transfer);}
  };
  std::shared_ptr<HarmonyUsbBridge> bridge;
  libusb_context* context=nullptr;
  libusb_device_handle* device=nullptr;
  int fd=-1;
  bool pipe_open=false;
  std::atomic<bool> device_removed{false};
  std::vector<int> claimed;
  std::vector<int> detached;
  std::vector<std::unique_ptr<Slot>> slots;
  std::mutex mutex;
  std::condition_variable changed;
  size_t pending=0;
  bool running=false,events=false,exited=true,abandoned=false;
  bool cleaning=false;
  uint64_t epoch=0;
  explicit Impl(std::shared_ptr<HarmonyUsbBridge> b):bridge(std::move(b)){}
  CameraStatus error(const char* operation,int code) {
    if(code==LIBUSB_ERROR_NO_DEVICE)device_removed=true;
    return usb_error(operation,code);
  }
  bool fenced(){
    std::lock_guard<std::mutex> lock(mutex);
    return !running && (pending>0 || !exited);
  }
  CameraStatus system(HarmonyUsbOperation op,HarmonyUsbReply& reply,const std::string& id={}) {
    HarmonyUsbCommand c;c.operation=op;c.device_id=id;return bridge->execute(c,reply);
  }
  CameraStatus release() {
    // Only called with no pending transfers and after the event loop exited.
    {
      std::lock_guard<std::mutex> lock(mutex);
      if(pending || !exited)return {CameraCode::kInvalidState,"原生 USB 请求尚未安全结束，禁止释放系统连接"};
    }
    slots.clear();
    if(device){
      for(auto it=claimed.rbegin();it!=claimed.rend();++it)libusb_release_interface(device,*it);
      // Restore only drivers that this owner actually detached, after releasing
      // all of its claims. Never attach/detach an interface owned by another fd.
      for(auto it=detached.rbegin();it!=detached.rend();++it)libusb_attach_kernel_driver(device,*it);
      libusb_close(device);device=nullptr;
    }
    claimed.clear();detached.clear();
    if(context){libusb_exit(context);context=nullptr;}
    if(fd>=0){close_fd(fd);fd=-1;}
    HarmonyUsbReply reply;
    if(pipe_open){
      HarmonyUsbCommand command;command.operation=HarmonyUsbOperation::kClose;
      command.native_released=true;command.device_removed=device_removed.load();
      auto status=bridge->execute(command,reply);if(!status)return status;pipe_open=false;
    }
    return {};
  }
  static void LIBUSB_CALL callback(libusb_transfer* t) {
    auto& slot=*static_cast<Slot*>(t->user_data);auto& s=*slot.owner;
    if(t->status==LIBUSB_TRANSFER_NO_DEVICE)s.device_removed=true;
    bool deliver=false;
    {std::lock_guard<std::mutex> lock(s.mutex);deliver=s.running && slot.pending;}
    bool fatal=false;
    if(deliver){
      if(t->status==LIBUSB_TRANSFER_COMPLETED || t->status==LIBUSB_TRANSFER_TIMED_OUT){
        const auto stride=uint32_t(slot.bytes.size()/slot.packets.size());
        const bool layout=t->num_iso_packets==int(slot.packets.size()) && t->length==int(slot.bytes.size());
        for(size_t i=0;i<slot.packets.size();++i){
          const auto& p=t->iso_packet_desc[i];
          const bool ok=layout && t->status==LIBUSB_TRANSFER_COMPLETED &&
              p.length==stride && p.actual_length<=stride && p.status==LIBUSB_TRANSFER_COMPLETED;
          slot.packets[i]={stride,ok?p.actual_length:0,ok?0:1};
        }
        s.bridge->push_packets(s.epoch,slot.bytes.data(),slot.bytes.size(),slot.packets.data(),slot.packets.size());
      } else if(t->status!=LIBUSB_TRANSFER_CANCELLED){
        fatal=true;s.bridge->push_event(s.epoch,{t->status==LIBUSB_TRANSFER_NO_DEVICE?
            CameraCode::kDisconnected:CameraCode::kStreamInterrupted,"原生 FD 等时传输中断，状态 "+std::to_string(t->status)});
      }
    }
    CameraStatus status;
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      if(!slot.pending)return;
      if(s.running && !fatal && t->status!=LIBUSB_TRANSFER_CANCELLED){
        const int rc=libusb_submit_transfer(t);
        if(rc==0)return;
        status=s.error("原生 FD 重新提交",rc);
      }
      if(fatal || !status)s.running=false;
      slot.pending=false;--s.pending;s.changed.notify_all();
    }
    if(!status)s.bridge->push_event(s.epoch,{CameraCode::kStreamInterrupted,status.message});
  }
};
std::mutex HarmonyFdUsbTransport::Impl::orphan_mutex;
std::shared_ptr<HarmonyFdUsbTransport::Impl> HarmonyFdUsbTransport::Impl::orphan;
HarmonyFdUsbTransport::HarmonyFdUsbTransport(std::shared_ptr<HarmonyUsbBridge> b):impl_(std::make_shared<Impl>(std::move(b))){}
HarmonyFdUsbTransport::~HarmonyFdUsbTransport(){
  if(!close()){
    auto s=impl_;
    // Keep the event loop and buffers alive. Do not force-close an fd while
    // the kernel/libusb may still access its URBs. Reconnect is fenced globally.
    std::lock_guard<std::mutex> gate(Impl::orphan_mutex);Impl::orphan=s;
    std::lock_guard<std::mutex> lock(s->mutex);s->abandoned=true;
  }
}
CameraStatus HarmonyFdUsbTransport::enumerate(std::vector<CameraUsbDevice>& out){
  HarmonyUsbReply reply;auto status=impl_->system(HarmonyUsbOperation::kEnumerate,reply);
  if(status)out=std::move(reply.devices);return status;
}
CameraStatus HarmonyFdUsbTransport::open(const std::string& id){
  auto& s=*impl_;
  std::shared_ptr<Impl> old;
  {
    std::lock_guard<std::mutex> gate(Impl::orphan_mutex);
    old=Impl::orphan;
    if(old){
      std::lock_guard<std::mutex> lock(old->mutex);
      if(old->pending || !old->exited || old->cleaning)
        return {CameraCode::kInvalidState,"旧原生 USB 请求尚未安全结束，已禁止创建第二个队列"};
      old->cleaning=true;
    }
  }
  if(old){
    // No event thread remains to retry a failed system close. The next open
    // drives exactly one cleanup attempt before allocating another connection.
    const auto cleaned=old->release();
    {std::lock_guard<std::mutex> lock(old->mutex);old->cleaning=false;}
    if(!cleaned)return cleaned;
    std::lock_guard<std::mutex> gate(Impl::orphan_mutex);
    if(Impl::orphan==old)Impl::orphan.reset();
  }
  if(s.pipe_open || s.device)return {CameraCode::kInvalidState,"原生 USB 连接尚未关闭"};
  s.device_removed=false; // Evidence belongs to one open, never a later device.
  HarmonyUsbReply reply;s.pipe_open=true;
  auto status=s.system(HarmonyUsbOperation::kOpen,reply,id);
  if(status)status=s.system(HarmonyUsbOperation::kGetFd,reply);
  if(!status){close();return status;}
  const int borrowed=reply.fd;
  // fcntl rejects closed/non-fd positive values, including SDK error codes.
  if((s.fd=duplicate_fd(borrowed))<0){close();return {CameraCode::kOpenFailed,"系统 USB FD 无效或无法复制"};}
  UsbCallLog log;
  libusb_init_option options[3]{};
  options[0].option=LIBUSB_OPTION_NO_DEVICE_DISCOVERY;
  options[1].option=LIBUSB_OPTION_LOG_LEVEL;options[1].value.ival=LIBUSB_LOG_LEVEL_WARNING;
  options[2].option=LIBUSB_OPTION_LOG_CB;options[2].value.log_cbval=capture_usb_log;
  auto failed_open=[&](const char* stage,int error){
    auto failure=s.error(stage,error); // Preserve original diagnostics before cleanup.
    const auto cleanup=close();
    if(!cleanup)failure.message+="；清理失败："+cleanup.message;
    return failure;
  };
  int rc=libusb_init_context(&s.context,options,3);
  if(rc<0)return failed_open("初始化原生 USB 库",rc);
  log.details.clear();
  rc=libusb_wrap_sys_device(s.context,intptr_t(s.fd),&s.device);
  if(rc<0)return failed_open("接管系统 USB FD",rc);
  // Match usbManager.claimInterface(..., true) explicitly in claim(). Keeping
  // libusb auto-detach off avoids depending on Linux's DISCONNECT_CLAIM ioctl
  // and lets us restore only the drivers we personally detached on Harmony.
  libusb_set_auto_detach_kernel_driver(s.device,0);
  libusb_device_descriptor d{};rc=libusb_get_device_descriptor(libusb_get_device(s.device),&d);
  if(rc<0)return failed_open("读取 FD 设备描述符",rc);
  if(d.idVendor!=cs30::kVendorId || d.idProduct!=cs30::kProductId){
    close();return {CameraCode::kOpenFailed,"授权 FD 的设备描述符不是 CS30"};
  }
  // A successful wrapper/cache alone does not prove that this kernel accepts
  // USB control ioctls through the granted fd. Read an actual standard device
  // descriptor before vendor startup commands or ISO queue creation.
  log.details.clear();
  unsigned char descriptor[LIBUSB_DT_DEVICE_SIZE]{};
  rc=libusb_control_transfer(s.device,LIBUSB_ENDPOINT_IN,LIBUSB_REQUEST_GET_DESCRIPTOR,
      uint16_t(LIBUSB_DT_DEVICE<<8),0,descriptor,sizeof(descriptor),1000);
  if(rc<0)return failed_open("验证 FD 控制传输",rc);
  if(rc!=sizeof(descriptor) || descriptor[0]!=LIBUSB_DT_DEVICE_SIZE || descriptor[1]!=LIBUSB_DT_DEVICE ||
      (uint16_t(descriptor[8])|uint16_t(descriptor[9])<<8)!=cs30::kVendorId ||
      (uint16_t(descriptor[10])|uint16_t(descriptor[11])<<8)!=cs30::kProductId){
    close();return {CameraCode::kOpenFailed,"FD 控制传输的实际设备描述符不匹配或长度不足"};
  }
  const int speed=libusb_get_device_speed(libusb_get_device(s.device));
  if(speed!=LIBUSB_SPEED_UNKNOWN && speed<LIBUSB_SPEED_HIGH){
    close();return {CameraCode::kOpenFailed,"CS30 需要 USB 高速连接"};
  }
  return {};
}
CameraStatus HarmonyFdUsbTransport::claim(int id){
  UsbCallLog log;
  auto& s=*impl_;if(!s.device)return {CameraCode::kInvalidState,"USB 未打开"};
  if(s.fenced())return {CameraCode::kInvalidState,"旧原生 USB 请求尚未结束"};
  if(std::find(s.claimed.begin(),s.claimed.end(),id)!=s.claimed.end())return {};
  const std::string stage="原生 FD 接管接口 "+std::to_string(id);
  const int driver=libusb_kernel_driver_active(s.device,id);
  const std::string driver_details=log.details;
  bool detached_now=false;
  if(driver==1){
    log.details.clear();
    const int moved=libusb_detach_kernel_driver(s.device,id);
    if(moved<0 && moved!=LIBUSB_ERROR_NOT_FOUND)
      return s.error(("原生 FD 移交系统驱动，接口 "+std::to_string(id)).c_str(),moved);
    if(moved==0){
      if(std::find(s.detached.begin(),s.detached.end(),id)==s.detached.end())s.detached.push_back(id);
      detached_now=true;
    }
  } else if(driver==LIBUSB_ERROR_NO_DEVICE){
    return s.error(stage.c_str(),driver);
  }
  // A failed/unsupported driver query is not proof that a driver is present.
  // Like the system bridge, try a normal claim without detaching anything.
  log.details.clear();
  const int rc=libusb_claim_interface(s.device,id);
  if(rc==0){s.claimed.push_back(id);return {};}
  auto failure=s.error(stage.c_str(),rc);
  if(rc==LIBUSB_ERROR_BUSY){
    failure.message+=driver==0?"；接口仍被其他 USB 连接占用":
        (driver==1?"；系统驱动移交后接口仍被占用":"；无法确认系统驱动状态，接口仍被占用");
  }
  if(driver<0){
    failure.message+="；驱动查询："+std::string(libusb_error_name(driver))+" ("+std::to_string(driver)+")";
    if(!driver_details.empty())failure.message+="；"+driver_details;
  }
  if(detached_now){
    const int restored=libusb_attach_kernel_driver(s.device,id);
    if(restored==0 || restored==LIBUSB_ERROR_NOT_FOUND)
      s.detached.erase(std::remove(s.detached.begin(),s.detached.end(),id),s.detached.end());
    else failure.message+="；归还系统驱动失败，关闭时将再次归还";
  }
  return failure;
}
CameraStatus HarmonyFdUsbTransport::set_alt(int id,int alt){
  UsbCallLog log;
  auto& s=*impl_;if(!s.device)return {CameraCode::kInvalidState,"USB 未打开"};
  if(s.fenced())return {CameraCode::kInvalidState,"旧原生 USB 请求尚未结束，禁止切换接口"};
  if(alt==0 && std::find(s.claimed.begin(),s.claimed.end(),id)==s.claimed.end())return {};
  return s.error("原生 FD 设置接口",libusb_set_interface_alt_setting(s.device,id,alt));
}
CameraStatus HarmonyFdUsbTransport::control(const CameraUsbControl& c,std::vector<uint8_t>& out){
  UsbCallLog log;
  auto& s=*impl_;if(!s.device)return {CameraCode::kInvalidState,"USB 未打开"};
  if(s.fenced())return {CameraCode::kInvalidState,"旧原生 USB 请求尚未结束，禁止控制请求"};
  const bool input=(c.request_type&0x80)!=0;
  if(!input && c.data.size()!=c.length)return {CameraCode::kIoError,"USB 控制请求长度错误"};
  auto data=input?std::vector<uint8_t>(c.length):c.data;
  const int n=libusb_control_transfer(s.device,c.request_type,c.request,c.value,c.index,data.data(),c.length,c.timeout_ms);
  if(n<0)return s.error("原生 FD 控制请求",n);
  if(n>c.length || (!input && n!=c.length) || (input && c.length && n==0))
    return {CameraCode::kIoError,"原生 FD 控制请求返回长度异常"};
  out.clear();if(input){data.resize(size_t(n));out=std::move(data);}return {};
}
CameraStatus HarmonyFdUsbTransport::start_iso(const CameraIsoConfig& c,PacketSink packets,EventSink events){
  UsbCallLog log;
  auto s=impl_;
  if(!s->device || !s->slots.empty())return {CameraCode::kInvalidState,"旧原生接收队列尚未结束"};
  if(!c.transfers || c.transfers>32 || !c.packets || c.packets>128 || !c.packet_bytes || c.packet_bytes>3072)
    return {CameraCode::kStartFailed,"原生等时接收参数错误"};
  const int capacity=libusb_get_max_iso_packet_size(libusb_get_device(s->device),c.endpoint);
  if(capacity<int(c.packet_bytes))return {CameraCode::kUnsupportedProfile,"原生等时端点容量不足"};
  uint32_t count=std::min(8u,c.packets);
  for(;;){
    s->epoch=s->bridge->reserve_epoch();
    s->bridge->set_sinks(s->epoch,packets,events,size_t(count)*c.packet_bytes);
    for(uint32_t i=0;i<c.transfers;++i){
      auto slot=std::make_unique<Impl::Slot>();slot->owner=s.get();
      slot->bytes.resize(size_t(count)*c.packet_bytes);slot->packets.resize(count);
      slot->transfer=libusb_alloc_transfer(int(count));
      if(!slot->transfer){stop_iso();return {CameraCode::kStartFailed,"无法分配原生 USB 请求"};}
      libusb_fill_iso_transfer(slot->transfer,s->device,c.endpoint,slot->bytes.data(),int(slot->bytes.size()),
          int(count),Impl::callback,slot.get(),c.timeout_ms);
      libusb_set_iso_packet_lengths(slot->transfer,c.packet_bytes);s->slots.push_back(std::move(slot));
    }
    {std::lock_guard<std::mutex> lock(s->mutex);s->events=true;s->exited=false;}
    try {
      std::thread([s]{
        for(;;){
          {std::lock_guard<std::mutex> lock(s->mutex);if(!s->events || (s->abandoned && s->pending==0))break;}
          timeval wait{0,100000};
          const int rc=libusb_handle_events_timeout_completed(s->context,&wait,nullptr);
          if(rc<0 && rc!=LIBUSB_ERROR_INTERRUPTED){
            bool notify=false;
            {std::lock_guard<std::mutex> lock(s->mutex);notify=s->running;s->running=false;}
            if(rc==LIBUSB_ERROR_NO_DEVICE)s->device_removed=true;
            if(notify)s->bridge->push_event(s->epoch,{CameraCode::kStreamInterrupted,s->error("原生 USB 事件循环",rc).message});
            // Avoid a hot spin while waiting for cancellation completions.
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
          }
        }
        bool abandoned=false;
        {std::lock_guard<std::mutex> lock(s->mutex);
          s->exited=true;abandoned=s->abandoned;s->cleaning=abandoned;s->changed.notify_all();}
        if(abandoned){
          const auto released=s->release();
          {std::lock_guard<std::mutex> lock(s->mutex);s->cleaning=false;}
          if(released){
            std::lock_guard<std::mutex> gate(Impl::orphan_mutex);
            if(Impl::orphan==s)Impl::orphan.reset();
          }
        }
      }).detach();
    } catch(...){
      {std::lock_guard<std::mutex> lock(s->mutex);s->events=false;s->exited=true;}
      stop_iso();return {CameraCode::kStartFailed,"无法启动原生 USB 事件线程"};
    }
    int rc=0;
    {std::lock_guard<std::mutex> lock(s->mutex);s->running=true;
      for(auto& slot:s->slots){
        slot->pending=true;++s->pending;rc=libusb_submit_transfer(slot->transfer);
        if(rc<0){slot->pending=false;--s->pending;s->running=false;break;}
      }
    }
    if(rc==0)return {};
    const auto failed=s->error("原生 FD 提交等时请求",rc);
    const auto drained=stop_iso();if(!drained)return drained;
    if(count==1 || (rc!=LIBUSB_ERROR_IO && rc!=LIBUSB_ERROR_NO_MEM))return failed;
    count=std::max(1u,count/2);
  }
}
CameraStatus HarmonyFdUsbTransport::stop_iso(){
  auto s=impl_;
  s->bridge->set_sinks(0,{},{}); // Callback barrier before capture-session reset.
  std::unique_lock<std::mutex> lock(s->mutex);s->running=false;
  for(const auto& slot:s->slots)if(slot->pending)libusb_cancel_transfer(slot->transfer);
  if(!s->changed.wait_for(lock,std::chrono::seconds(3),[&]{return s->pending==0;}))
    return {CameraCode::kIoError,"原生 USB 取消等待超时；旧连接和缓冲已隔离"};
  s->events=false;if(s->context)libusb_interrupt_event_handler(s->context);
  if(!s->changed.wait_for(lock,std::chrono::seconds(1),[&]{return s->exited;}))
    return {CameraCode::kIoError,"原生 USB 事件循环尚未结束；已禁止重新打开"};
  s->slots.clear();return {};
}
CameraStatus HarmonyFdUsbTransport::close(){
  auto status=stop_iso();if(!status)return status;
  return impl_->release();
}
} // namespace lingtouch
