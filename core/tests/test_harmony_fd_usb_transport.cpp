// Fault-injection tests for the Harmony FD transport. Only the OS/libusb
// boundary is simulated; request submission, callback draining and fd ownership
// use the production implementation. This does not validate a tablet driver.
#include "../../apps/harmony/entry/src/main/cpp/harmony_fd_usb_transport.h"
#include "test_harness.h"
#include <libusb.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <future>
#include <set>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#define TEST_OPEN_NULL() _open("NUL",_O_RDWR)
#define TEST_CLOSE(fd) _close(fd)
#else
#include <unistd.h>
#define TEST_OPEN_NULL() open("/dev/null",O_RDWR)
#define TEST_CLOSE(fd) close(fd)
#endif

struct libusb_context {};
struct libusb_device {};
struct libusb_device_handle {};
namespace {
using namespace lingtouch;
using namespace std::chrono_literals;
struct MockUsb {
  std::mutex mutex;
  std::condition_variable cv;
  std::set<libusb_transfer*> submitted,callbacks;
  std::deque<libusb_transfer*> ready;
  bool interrupted=false,fd_open=false,device_open=false;
  int submit_calls=0,fail_submit=0,allocations=0,frees=0,control_error=0;
  int submit_error=LIBUSB_ERROR_IO,max_bytes=400000;
  int init_error=0,wrap_error=0,descriptor_error=0,descriptor_length=LIBUSB_DT_DEVICE_SIZE;
  int init_calls=0,wrap_calls=0,probe_calls=0,exits=0;
  int log_bytes=0;
  bool wrong_descriptor=false;
  libusb_log_cb logger=nullptr;
  std::set<int> kernel_drivers,other_owners,native_claims;
  std::vector<int> driver_detaches,driver_attaches,claims,releases;
  int driver_error=0,detach_error=0,claim_error=0,attach_failures=0;
  std::vector<int> submitted_packets;
  int speed=LIBUSB_SPEED_HIGH;
  bool hold_cancel=false;
  bool fail_close=false;
  bool last_close_released=false,last_close_removed=false;
  int close_commands=0;
  int borrowed=-1,duplicate=-1,fd_override=0;
  void reset() {
    std::lock_guard<std::mutex> lock(mutex);
    LT_CHECK(submitted.empty() && callbacks.empty() && ready.empty());
    interrupted=false;fd_open=false;device_open=false;
    submit_calls=fail_submit=allocations=frees=control_error=0;speed=LIBUSB_SPEED_HIGH;
    submit_error=LIBUSB_ERROR_IO;max_bytes=400000;submitted_packets.clear();
    init_error=wrap_error=descriptor_error=init_calls=wrap_calls=probe_calls=exits=0;
    log_bytes=0;
    descriptor_length=LIBUSB_DT_DEVICE_SIZE;wrong_descriptor=false;logger=nullptr;
    kernel_drivers.clear();other_owners.clear();native_claims.clear();
    driver_detaches.clear();driver_attaches.clear();claims.clear();releases.clear();
    driver_error=detach_error=claim_error=attach_failures=0;
    hold_cancel=false;fail_close=false;borrowed=duplicate=-1;fd_override=0;
    last_close_released=last_close_removed=false;close_commands=0;
  }
  void complete_one(bool bad_packet=false,bool bad_count=false,libusb_transfer_status status=LIBUSB_TRANSFER_COMPLETED) {
    std::lock_guard<std::mutex> lock(mutex);
    if(submitted.empty()){LT_CHECK(false);return;}
    auto* t=*submitted.begin();t->status=status;
    if(bad_packet)t->iso_packet_desc[0].actual_length=0xffffffffu;
    if(bad_count)++t->num_iso_packets;
    ready.push_back(t);cv.notify_all();
  }
} mock;
libusb_context context;
libusb_device device;
libusb_device_handle handle;
std::shared_ptr<HarmonyUsbBridge> host() {
  auto bridge=std::make_shared<HarmonyUsbBridge>();auto* raw=bridge.get();
  bridge->set_dispatcher([raw](const HarmonyUsbCommand& c){
    HarmonyUsbReply r;
    if(c.operation==HarmonyUsbOperation::kEnumerate)r.devices={{"test",true}};
    if(c.operation==HarmonyUsbOperation::kOpen){mock.fd_open=true;mock.borrowed=TEST_OPEN_NULL();LT_CHECK(mock.borrowed>=0);}
    if(c.operation==HarmonyUsbOperation::kGetFd)r.fd=mock.fd_override?mock.fd_override:mock.borrowed;
    if(c.operation==HarmonyUsbOperation::kClose){
      ++mock.close_commands;mock.last_close_released=c.native_released;mock.last_close_removed=c.device_removed;
      LT_CHECK(c.native_released && mock.submitted.empty() && mock.callbacks.empty() && !mock.device_open);
    }
    if(c.operation==HarmonyUsbOperation::kClose && mock.fd_open){
      if(mock.fail_close){raw->complete(c.request_id,{CameraCode::kIoError,"simulated pipe close failure"},{});return true;}
      std::lock_guard<std::mutex> lock(mock.mutex);
      LT_CHECK(mock.submitted.empty() && mock.callbacks.empty() && !mock.device_open);
      TEST_CLOSE(mock.borrowed);mock.borrowed=-1;mock.fd_open=false;
    }
    raw->complete(c.request_id,{},std::move(r));return true;
  });
  return bridge;
}
CameraIsoConfig config(){CameraIsoConfig c;c.transfers=4;c.packets=2;return c;}
}

extern "C" {
int LIBUSB_CALL libusb_init_context(libusb_context** ctx,const libusb_init_option options[],int count) {
  ++mock.init_calls;
  LT_CHECK(count==3 && options[0].option==LIBUSB_OPTION_NO_DEVICE_DISCOVERY);
  LT_CHECK(options[1].option==LIBUSB_OPTION_LOG_LEVEL && options[1].value.ival==LIBUSB_LOG_LEVEL_WARNING);
  LT_CHECK(options[2].option==LIBUSB_OPTION_LOG_CB && options[2].value.log_cbval);
  mock.logger=options[2].value.log_cbval;
  if(mock.init_error){
    mock.logger(nullptr,LIBUSB_LOG_LEVEL_ERROR,"failed to parse kernel release\n");
    if(mock.log_bytes){const std::string noise(size_t(mock.log_bytes),'X');mock.logger(nullptr,LIBUSB_LOG_LEVEL_WARNING,noise.c_str());}
    *ctx=nullptr;return mock.init_error;
  }
  *ctx=&context;return 0;
}
int LIBUSB_CALL libusb_wrap_sys_device(libusb_context*,intptr_t fd,libusb_device_handle** out) {
  ++mock.wrap_calls;
  LT_CHECK(fd>=0 && fd!=mock.borrowed && mock.fd_open);mock.duplicate=int(fd);
  if(mock.wrap_error){mock.logger(&context,LIBUSB_LOG_LEVEL_ERROR,"connectinfo failed, errno=25\n");return mock.wrap_error;}
  *out=&handle;mock.device_open=true;return 0;
}
int LIBUSB_CALL libusb_set_auto_detach_kernel_driver(libusb_device_handle*,int enable) {
  LT_CHECK(enable==0);return 0;
}
libusb_device* LIBUSB_CALL libusb_get_device(libusb_device_handle*){return &device;}
int LIBUSB_CALL libusb_get_device_descriptor(libusb_device*,libusb_device_descriptor* d) {
  *d={};d->idVendor=cs30::kVendorId;d->idProduct=cs30::kProductId;return 0;
}
int LIBUSB_CALL libusb_get_device_speed(libusb_device*){return mock.speed;}
int LIBUSB_CALL libusb_kernel_driver_active(libusb_device_handle*,int id){
  return mock.driver_error?mock.driver_error:(mock.kernel_drivers.count(id)?1:0);
}
int LIBUSB_CALL libusb_detach_kernel_driver(libusb_device_handle*,int id){
  mock.driver_detaches.push_back(id);
  if(mock.detach_error)return mock.detach_error;
  if(!mock.kernel_drivers.erase(id))return LIBUSB_ERROR_NOT_FOUND;
  return 0;
}
int LIBUSB_CALL libusb_attach_kernel_driver(libusb_device_handle*,int id){
  mock.driver_attaches.push_back(id);
  if(mock.attach_failures>0){--mock.attach_failures;return LIBUSB_ERROR_ACCESS;}
  LT_CHECK(!mock.native_claims.count(id));mock.kernel_drivers.insert(id);return 0;
}
int LIBUSB_CALL libusb_claim_interface(libusb_device_handle*,int id){
  mock.claims.push_back(id);
  if(mock.claim_error)return mock.claim_error;
  if(mock.kernel_drivers.count(id) || mock.other_owners.count(id))return LIBUSB_ERROR_BUSY;
  mock.native_claims.insert(id);return 0;
}
int LIBUSB_CALL libusb_release_interface(libusb_device_handle*,int id){
  mock.releases.push_back(id);LT_CHECK(mock.native_claims.erase(id)==1);return 0;
}
int LIBUSB_CALL libusb_set_interface_alt_setting(libusb_device_handle*,int,int){return 0;}
int LIBUSB_CALL libusb_get_max_iso_packet_size(libusb_device*,unsigned char){return 3072;}
int LIBUSB_CALL libusb_control_transfer(libusb_device_handle*,uint8_t type,uint8_t request,uint16_t value,uint16_t,
                                       unsigned char* bytes,uint16_t length,unsigned int) {
  if(type==LIBUSB_ENDPOINT_IN && request==LIBUSB_REQUEST_GET_DESCRIPTOR && value==(LIBUSB_DT_DEVICE<<8)){
    ++mock.probe_calls;LT_CHECK(length==LIBUSB_DT_DEVICE_SIZE);
    if(mock.descriptor_error){mock.logger(&context,LIBUSB_LOG_LEVEL_ERROR,"device control ioctl unsupported\n");return mock.descriptor_error;}
    std::fill(bytes,bytes+length,0);bytes[0]=LIBUSB_DT_DEVICE_SIZE;bytes[1]=LIBUSB_DT_DEVICE;
    bytes[8]=uint8_t(lingtouch::cs30::kVendorId);bytes[9]=uint8_t(lingtouch::cs30::kVendorId>>8);
    bytes[10]=uint8_t(lingtouch::cs30::kProductId);bytes[11]=uint8_t(lingtouch::cs30::kProductId>>8);
    if(mock.wrong_descriptor)bytes[10]^=1;
    return mock.descriptor_length;
  }
  if(mock.control_error)return mock.control_error;
  if(type&0x80)std::fill(bytes,bytes+length,0x5a);return length;
}
libusb_transfer* LIBUSB_CALL libusb_alloc_transfer(int packets) {
  ++mock.allocations;
  return static_cast<libusb_transfer*>(std::calloc(1,sizeof(libusb_transfer)+size_t(packets)*sizeof(libusb_iso_packet_descriptor)));
}
void LIBUSB_CALL libusb_free_transfer(libusb_transfer* t) {
  std::lock_guard<std::mutex> lock(mock.mutex);
  LT_CHECK(!mock.submitted.count(t) && !mock.callbacks.count(t));++mock.frees;std::free(t);
}
int LIBUSB_CALL libusb_submit_transfer(libusb_transfer* t) {
  std::lock_guard<std::mutex> lock(mock.mutex);
  mock.submitted_packets.push_back(t->num_iso_packets);
  if(++mock.submit_calls==mock.fail_submit || t->length>mock.max_bytes)return mock.submit_error;
  LT_CHECK(!mock.submitted.count(t));mock.submitted.insert(t);return 0;
}
int LIBUSB_CALL libusb_cancel_transfer(libusb_transfer* t) {
  std::lock_guard<std::mutex> lock(mock.mutex);
  if(mock.hold_cancel)return LIBUSB_ERROR_NOT_FOUND;
  if(!mock.submitted.count(t) || std::find(mock.ready.begin(),mock.ready.end(),t)!=mock.ready.end())
    return LIBUSB_ERROR_NOT_FOUND;
  t->status=LIBUSB_TRANSFER_CANCELLED;mock.ready.push_back(t);mock.cv.notify_all();return 0;
}
int LIBUSB_CALL libusb_handle_events_timeout_completed(libusb_context*,timeval*,int*) {
  libusb_transfer* t=nullptr;
  {
    std::unique_lock<std::mutex> lock(mock.mutex);
    mock.cv.wait_for(lock,5ms,[]{return !mock.ready.empty() || mock.interrupted;});
    mock.interrupted=false;
    if(mock.ready.empty())return 0;
    t=mock.ready.front();mock.ready.pop_front();mock.submitted.erase(t);mock.callbacks.insert(t);
  }
  t->callback(t);
  {std::lock_guard<std::mutex> lock(mock.mutex);mock.callbacks.erase(t);}
  return 0;
}
void LIBUSB_CALL libusb_interrupt_event_handler(libusb_context*) {
  std::lock_guard<std::mutex> lock(mock.mutex);mock.interrupted=true;mock.cv.notify_all();
}
void LIBUSB_CALL libusb_close(libusb_device_handle*) {
  std::lock_guard<std::mutex> lock(mock.mutex);
  LT_CHECK(mock.submitted.empty() && mock.callbacks.empty() && mock.native_claims.empty());mock.device_open=false;
}
void LIBUSB_CALL libusb_exit(libusb_context*){++mock.exits;}
const char* LIBUSB_CALL libusb_error_name(int){return "simulated USB error";}
}

LT_TEST(harmony_fd_close_waits_for_callback_before_releasing_borrowed_fd) {
  mock.reset();HarmonyFdUsbTransport usb(host());
  LT_CHECK(usb.open("test") && usb.claim(0) && usb.claim(1));
  std::promise<void> entered,release;auto started=entered.get_future(),released=release.get_future();
  LT_CHECK(usb.start_iso(config(),[&](const uint8_t*,size_t,const IsoPacketDesc*,size_t){
    entered.set_value();released.wait();
  },{}));
  mock.complete_one();LT_CHECK(started.wait_for(2s)==std::future_status::ready);
  auto closing=std::async(std::launch::async,[&]{return usb.close();});
  LT_CHECK(closing.wait_for(50ms)==std::future_status::timeout);
  LT_CHECK(mock.fd_open);release.set_value();
  LT_CHECK(closing.wait_for(2s)==std::future_status::ready);LT_CHECK(closing.get());
  LT_CHECK(!mock.fd_open && mock.allocations==mock.frees);
}
LT_TEST(harmony_fd_initialization_and_wrapping_have_distinct_errors_and_cleanup) {
  mock.reset();mock.init_error=LIBUSB_ERROR_OTHER;HarmonyFdUsbTransport usb(host());
  auto result=usb.open("test");
  LT_CHECK(!result && result.message.find("初始化原生 USB 库")!=std::string::npos);
  LT_CHECK(result.message.find("failed to parse kernel release")!=std::string::npos);
  LT_CHECK(mock.init_calls==1 && mock.wrap_calls==0 && mock.exits==0 && !mock.fd_open);
  mock.init_error=0;mock.wrap_error=LIBUSB_ERROR_IO;
  result=usb.open("test");
  LT_CHECK(!result && result.message.find("接管系统 USB FD")!=std::string::npos);
  LT_CHECK(result.message.find("errno=25")!=std::string::npos);
  LT_CHECK(result.message.find("failed to parse kernel release")==std::string::npos);
  LT_CHECK(mock.probe_calls==0 && mock.exits==1 && !mock.fd_open && !mock.device_open);
  mock.wrap_error=0;LT_CHECK(usb.open("test") && mock.probe_calls==1);LT_CHECK(usb.close());
}
LT_TEST(harmony_fd_requires_actual_control_descriptor_not_only_cached_wrapper) {
  for(const int failure:{LIBUSB_ERROR_ACCESS,LIBUSB_ERROR_NOT_SUPPORTED,LIBUSB_ERROR_NO_DEVICE}){
    mock.reset();mock.descriptor_error=failure;HarmonyFdUsbTransport usb(host());
    const auto result=usb.open("test");
    LT_CHECK(!result && result.message.find("验证 FD 控制传输")!=std::string::npos);
    LT_CHECK(result.message.find("ioctl unsupported")!=std::string::npos);
    LT_CHECK(mock.probe_calls==1 && mock.exits==1 && mock.submit_calls==0 && !mock.fd_open && !mock.device_open);
    if(failure==LIBUSB_ERROR_NOT_SUPPORTED)LT_CHECK(result.code==CameraCode::kUnsupportedProfile);
  }
  for(const bool wrong_id:{false,true}){
    mock.reset();mock.descriptor_length=wrong_id?LIBUSB_DT_DEVICE_SIZE:LIBUSB_DT_DEVICE_SIZE-1;
    mock.wrong_descriptor=wrong_id;HarmonyFdUsbTransport usb(host());
    const auto result=usb.open("test");
    LT_CHECK(!result && result.message.find("描述符不匹配或长度不足")!=std::string::npos);
    LT_CHECK(mock.submit_calls==0 && !mock.fd_open && !mock.device_open);
  }
}
LT_TEST(harmony_fd_internal_error_text_is_bounded) {
  mock.reset();mock.init_error=LIBUSB_ERROR_OTHER;mock.log_bytes=10000;
  HarmonyFdUsbTransport usb(host());const auto result=usb.open("test");
  LT_CHECK(!result && result.message.size()<1300 && result.message.find('\n')==std::string::npos);
  LT_CHECK(!mock.fd_open && mock.wrap_calls==0);
}
LT_TEST(harmony_fd_claim_moves_only_active_kernel_drivers_and_restores_on_close) {
  mock.reset();mock.kernel_drivers={0,1};HarmonyFdUsbTransport usb(host());
  LT_CHECK(usb.open("test") && usb.claim(0) && usb.claim(1));
  LT_CHECK(mock.driver_detaches==std::vector<int>({0,1}) && mock.kernel_drivers.empty());
  LT_CHECK(usb.claim(0) && mock.claims==std::vector<int>({0,1}));
  LT_CHECK(usb.close());
  LT_CHECK(mock.releases==std::vector<int>({1,0}) && mock.driver_attaches==std::vector<int>({1,0}));
  LT_CHECK(mock.kernel_drivers==std::set<int>({0,1}) && !mock.fd_open);
}
LT_TEST(harmony_fd_busy_user_owner_is_not_detached_or_released) {
  mock.reset();mock.other_owners={0};HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
  const auto result=usb.claim(0);
  LT_CHECK(!result && result.message.find("接口 0")!=std::string::npos);
  LT_CHECK(result.message.find("其他 USB 连接占用")!=std::string::npos);
  LT_CHECK(usb.close() && mock.driver_detaches.empty() && mock.driver_attaches.empty() && mock.releases.empty());
  LT_CHECK(mock.other_owners==std::set<int>({0}));
}
LT_TEST(harmony_fd_failed_driver_handoff_does_not_claim_interface) {
  mock.reset();mock.kernel_drivers={0};mock.detach_error=LIBUSB_ERROR_ACCESS;
  HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));const auto result=usb.claim(0);
  LT_CHECK(!result && result.code==CameraCode::kPermissionDenied);
  LT_CHECK(result.message.find("移交系统驱动，接口 0")!=std::string::npos);
  LT_CHECK(usb.close() && mock.claims.empty() && mock.driver_attaches.empty());
  LT_CHECK(mock.kernel_drivers==std::set<int>({0}));
}
LT_TEST(harmony_fd_failed_claim_restores_its_driver_before_retry) {
  mock.reset();mock.kernel_drivers={0};mock.claim_error=LIBUSB_ERROR_BUSY;
  HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));LT_CHECK(!usb.claim(0));
  LT_CHECK(mock.driver_attaches==std::vector<int>({0}) && mock.kernel_drivers.count(0));
  mock.claim_error=0;LT_CHECK(usb.claim(0) && usb.close());
  LT_CHECK(mock.driver_detaches==std::vector<int>({0,0}) && mock.driver_attaches==std::vector<int>({0,0}));
}
LT_TEST(harmony_fd_failed_driver_restore_is_retained_for_close_retry) {
  mock.reset();mock.kernel_drivers={0};mock.claim_error=LIBUSB_ERROR_BUSY;mock.attach_failures=1;
  HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));const auto result=usb.claim(0);
  LT_CHECK(!result && result.message.find("关闭时将再次归还")!=std::string::npos);
  LT_CHECK(usb.close() && mock.driver_attaches==std::vector<int>({0,0}) && mock.kernel_drivers.count(0));
}
LT_TEST(harmony_fd_driver_query_failure_never_causes_speculative_detach) {
  mock.reset();mock.driver_error=LIBUSB_ERROR_NOT_SUPPORTED;
  HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test") && usb.claim(0));
  LT_CHECK(usb.close() && mock.driver_detaches.empty() && mock.driver_attaches.empty());
  mock.reset();mock.driver_error=LIBUSB_ERROR_NO_DEVICE;LT_CHECK(usb.open("test"));
  LT_CHECK(usb.claim(0).code==CameraCode::kDisconnected && mock.claims.empty());LT_CHECK(usb.close());
}
LT_TEST(harmony_fd_partial_submit_failure_drains_before_smaller_queue) {
  mock.reset();mock.fail_submit=3;HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
  LT_CHECK(usb.start_iso(config(),{},{}));
  LT_CHECK(mock.submitted.size()==4 && mock.submit_calls==7 && mock.frees==4);
  LT_CHECK(mock.fd_open);LT_CHECK(usb.close() && !mock.fd_open);
  LT_CHECK(mock.allocations==mock.frees);
}
LT_TEST(harmony_fd_phone_request_sizes_are_bounded_and_other_errors_do_not_retry) {
  mock.reset();mock.max_bytes=0;HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
  auto cfg=config();cfg.packets=32;
  LT_CHECK(!usb.start_iso(cfg,{},{}));
  LT_CHECK(mock.submitted_packets==std::vector<int>({8,4,2,1}));
  LT_CHECK(mock.submitted.empty() && mock.callbacks.empty() && mock.allocations==mock.frees);
  LT_CHECK(usb.close());
  mock.reset();mock.max_bytes=4*3072;mock.submit_error=LIBUSB_ERROR_NO_MEM;
  LT_CHECK(usb.open("test") && usb.start_iso(cfg,{},{}));
  LT_CHECK(mock.submitted_packets==std::vector<int>({8,4,4,4,4}));
  LT_CHECK(usb.close() && mock.allocations==mock.frees);
  mock.reset();mock.max_bytes=0;mock.submit_error=LIBUSB_ERROR_ACCESS;
  LT_CHECK(usb.open("test"));
  LT_CHECK(usb.start_iso(cfg,{},{}).code==CameraCode::kPermissionDenied);
  LT_CHECK(mock.submitted_packets==std::vector<int>({8}));LT_CHECK(usb.close());
}
LT_TEST(harmony_fd_bad_packet_keeps_stride_and_is_marked_damaged) {
  mock.reset();HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
  std::promise<void> checked;auto done=checked.get_future();
  LT_CHECK(usb.start_iso(config(),[&](const uint8_t*,size_t n,const IsoPacketDesc* p,size_t count){
    LT_CHECK(count==2 && n==6144 && p[0].length==3072 && p[1].length==3072);
    LT_CHECK(p[0].actual_length==0 && p[0].status!=0);checked.set_value();
  },{}));
  mock.complete_one(true);LT_CHECK(done.wait_for(2s)==std::future_status::ready);
  LT_CHECK(usb.close() && mock.allocations==mock.frees);
}
LT_TEST(harmony_fd_bad_descriptor_count_is_rejected_before_array_access) {
  mock.reset();HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
  std::promise<void> checked;auto done=checked.get_future();
  LT_CHECK(usb.start_iso(config(),[&](const uint8_t*,size_t,const IsoPacketDesc* p,size_t count){
    LT_CHECK(count==2 && p[0].status!=0 && p[1].status!=0);checked.set_value();
  },{}));
  mock.complete_one(false,true);const bool ready=done.wait_for(2s)==std::future_status::ready;
  LT_CHECK(ready);
  LT_CHECK(usb.close() && mock.allocations==mock.frees);
}
LT_TEST(harmony_fd_resubmit_failure_reports_error_and_can_stop) {
  mock.reset();mock.fail_submit=5;HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
  std::promise<CameraStatus> reported;auto event=reported.get_future();
  LT_CHECK(usb.start_iso(config(),{},[&](const CameraStatus& s){reported.set_value(s);}));
  mock.complete_one();const bool ready=event.wait_for(2s)==std::future_status::ready;
  LT_CHECK(ready);if(ready)LT_CHECK(event.get().code==CameraCode::kStreamInterrupted);
  LT_CHECK(usb.stop_iso() && usb.close());LT_CHECK(mock.allocations==mock.frees);
}
LT_TEST(harmony_fd_control_error_keeps_output_and_known_slow_connection_closes_fd) {
  mock.reset();HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
  CameraUsbControl request;request.request_type=0x80;request.length=4;
  std::vector<uint8_t> out{7};mock.control_error=LIBUSB_ERROR_TIMEOUT;
  LT_CHECK(!usb.control(request,out) && out==std::vector<uint8_t>{7});
  mock.control_error=0;LT_CHECK(usb.control(request,out) && out==std::vector<uint8_t>(4,0x5a));
  LT_CHECK(usb.close());mock.speed=LIBUSB_SPEED_FULL;
  LT_CHECK(!usb.open("test") && !mock.fd_open);
}
LT_TEST(harmony_fd_positive_sdk_error_is_never_used_as_fd) {
  for(const int code:{88080486,88080488}){
    mock.reset();mock.fd_override=code;HarmonyFdUsbTransport usb(host());
    LT_CHECK(!usb.open("test") && !mock.fd_open && !mock.device_open);
    LT_CHECK(mock.duplicate==-1);
  }
}
LT_TEST(harmony_fd_missing_cancel_completion_retains_buffers_then_recovers) {
  mock.reset();HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test") && usb.start_iso(config(),{},{}));
  {std::lock_guard<std::mutex> lock(mock.mutex);mock.hold_cancel=true;}
  auto begin=std::chrono::steady_clock::now();
  LT_CHECK(!usb.close());
  LT_CHECK(std::chrono::steady_clock::now()-begin<4s);
  LT_CHECK(mock.fd_open && mock.device_open && mock.frees==0);
  LT_CHECK(mock.close_commands==0); // No CLOSE proof while callbacks are missing.
  CameraUsbControl request;std::vector<uint8_t> out;
  LT_CHECK(!usb.set_alt(1,0) && !usb.control(request,out) && !usb.claim(1));
  LT_CHECK(!usb.open("test") && !usb.start_iso(config(),{},{}));
  {std::lock_guard<std::mutex> lock(mock.mutex);mock.hold_cancel=false;}
  LT_CHECK(usb.close() && !mock.fd_open && mock.allocations==mock.frees);
  LT_CHECK(usb.open("test") && usb.start_iso(config(),{},{}));
  LT_CHECK(usb.close());
}
LT_TEST(harmony_fd_destroyed_owner_quarantines_until_late_callbacks_drain) {
  mock.reset();auto bridge=host();
  auto usb=std::make_unique<HarmonyFdUsbTransport>(bridge);
  LT_CHECK(usb->open("test") && usb->start_iso(config(),{},{}));
  {std::lock_guard<std::mutex> lock(mock.mutex);mock.hold_cancel=true;}
  usb.reset(); // Returns after the bounded drain wait; it cannot free URBs.
  LT_CHECK(mock.fd_open && mock.device_open && mock.frees==0);
  HarmonyFdUsbTransport next(bridge);LT_CHECK(!next.open("test"));
  {
    std::lock_guard<std::mutex> lock(mock.mutex);mock.hold_cancel=false;
    for(auto* t:mock.submitted){t->status=LIBUSB_TRANSFER_CANCELLED;mock.ready.push_back(t);}
    mock.cv.notify_all();
  }
  bool reopened=false;
  const auto deadline=std::chrono::steady_clock::now()+3s;
  while(std::chrono::steady_clock::now()<deadline){
    if(next.open("test")){reopened=true;break;}
    std::this_thread::sleep_for(5ms);
  }
  LT_CHECK(reopened && mock.allocations==mock.frees);
  LT_CHECK(next.close() && !mock.fd_open);
}
LT_TEST(harmony_fd_system_close_failure_without_event_loop_has_retry_owner) {
  mock.reset();auto bridge=host();
  {
    HarmonyFdUsbTransport usb(bridge);LT_CHECK(usb.open("test"));
    mock.fail_close=true;
  }
  LT_CHECK(mock.fd_open && !mock.device_open && mock.allocations==mock.frees);
  HarmonyFdUsbTransport next(bridge);
  LT_CHECK(!next.open("test") && mock.fd_open);
  mock.fail_close=false;
  LT_CHECK(next.open("test"));
  LT_CHECK(next.start_iso(config(),{},{}));
  LT_CHECK(next.close() && !mock.fd_open);
}
LT_TEST(harmony_fd_resubmit_removal_is_proven_only_after_drain_and_resets_on_reopen) {
  mock.reset();mock.fail_submit=5;mock.submit_error=LIBUSB_ERROR_NO_DEVICE;
  HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
  std::promise<void> stopped;auto event=stopped.get_future();
  LT_CHECK(usb.start_iso(config(),{},[&](const CameraStatus&){stopped.set_value();}));
  mock.complete_one();LT_CHECK(event.wait_for(2s)==std::future_status::ready);
  LT_CHECK(usb.close() && mock.last_close_released && mock.last_close_removed);
  LT_CHECK(mock.allocations==mock.frees);
  LT_CHECK(usb.open("test") && usb.start_iso(config(),{},{}));
  LT_CHECK(usb.close() && mock.last_close_released && !mock.last_close_removed);
}
LT_TEST(harmony_fd_no_device_callback_is_distinct_from_other_transfer_errors) {
  for(const auto status:{LIBUSB_TRANSFER_NO_DEVICE,LIBUSB_TRANSFER_ERROR}){
    mock.reset();HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
    std::promise<CameraStatus> stopped;auto event=stopped.get_future();
    LT_CHECK(usb.start_iso(config(),{},[&](const CameraStatus& s){stopped.set_value(s);}));
    mock.complete_one(false,false,status);
    const bool ready=event.wait_for(2s)==std::future_status::ready;LT_CHECK(ready);
    if(ready)LT_CHECK(event.get().code==(status==LIBUSB_TRANSFER_NO_DEVICE?CameraCode::kDisconnected:CameraCode::kStreamInterrupted));
    LT_CHECK(usb.close() && mock.last_close_released);
    LT_CHECK(mock.last_close_removed==(status==LIBUSB_TRANSFER_NO_DEVICE));
    LT_CHECK(mock.allocations==mock.frees);
  }
}
LT_TEST(harmony_fd_control_no_device_marks_removal_but_timeout_does_not) {
  for(const int code:{LIBUSB_ERROR_NO_DEVICE,LIBUSB_ERROR_TIMEOUT}){
    mock.reset();HarmonyFdUsbTransport usb(host());LT_CHECK(usb.open("test"));
    CameraUsbControl request;request.request_type=0x80;request.length=4;
    std::vector<uint8_t> out;mock.control_error=code;
    LT_CHECK(!usb.control(request,out));
    LT_CHECK(usb.close() && mock.last_close_released);
    LT_CHECK(mock.last_close_removed==(code==LIBUSB_ERROR_NO_DEVICE));
  }
}
LT_TEST_MAIN()
