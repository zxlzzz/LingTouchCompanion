#include "find_frames.h"
#include "camera_napi.h"
#include "harmony_rotation.h"
#include "cs30_sensor_adapter.h"
#include "harmony_usb_transport.h"
#include "harmony_fd_usb_transport.h"
#include "napi_bytes.h"
#include "lingtouch/report_json.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <exception>
#include <utility>

namespace {
using namespace lingtouch;
napi_value text(napi_env e,const std::string& s){napi_value v;napi_create_string_utf8(e,s.c_str(),s.size(),&v);return v;}
napi_value number(napi_env e,double n){napi_value v;napi_create_double(e,n,&v);return v;}
napi_value object(napi_env e){napi_value v;napi_create_object(e,&v);return v;}
napi_value empty(napi_env e){napi_value v;napi_get_undefined(e,&v);return v;}
void put(napi_env e,napi_value o,const char* k,napi_value v){if(o && v)napi_set_named_property(e,o,k,v);}
bool string_arg(napi_env e,napi_value v,std::string& s) {
  size_t n=0;if(napi_get_value_string_utf8(e,v,nullptr,0,&n)!=napi_ok || n>4096)return false;
  std::vector<char> b(n+1);if(napi_get_value_string_utf8(e,v,b.data(),b.size(),&n)!=napi_ok)return false;
  s.assign(b.data(),n);return true;
}
bool integer(napi_env e,napi_value v,uint64_t& n) {
  double d=0;if(napi_get_value_double(e,v,&d)!=napi_ok || !std::isfinite(d) || d<0 || d>9007199254740991.0 || std::floor(d)!=d)return false;
  n=uint64_t(d);return true;
}
bool bytes(napi_env e,napi_value v,const uint8_t*& p,size_t& n) {
  return lingtouch_napi_bytes(e,v,&p,&n) && n<=8*1024*1024;
}
napi_value buffer(napi_env e,const std::vector<uint8_t>& data) {
  napi_value v=nullptr;void* p=nullptr;
  if(napi_create_arraybuffer(e,data.size(),&p,&v)!=napi_ok || (!data.empty() && !p)){
    napi_throw_error(e,nullptr,"无法分配相机数据缓冲");return nullptr;
  }
  if(!data.empty())std::memcpy(p,data.data(),data.size());return v;
}
// Inspect the acquired depth and the actual RGBA output, not Image load events.
// Called only on a diagnostic preview (once per five seconds per session).
napi_value depth_diagnostics(napi_env e,const DepthFrame& depth,const std::vector<uint8_t>& rgba) {
  uint32_t zero=0,below=0,in_range=0,above=0,min_mm=65536,max_mm=0;
  for(const auto mm:depth.depth_mm){
    if(mm==0){++zero;continue;}
    min_mm=std::min(min_mm,uint32_t(mm));max_mm=std::max(max_mm,uint32_t(mm));
    if(mm<100)++below;else if(mm<=5000)++in_range;else ++above;
  }
  uint32_t non_black=0,min_gray=255,max_gray=0,hash=2166136261u;
  for(size_t i=0;i<rgba.size();i+=4){
    const auto gray=rgba[i];if(gray)++non_black;
    min_gray=std::min(min_gray,uint32_t(gray));max_gray=std::max(max_gray,uint32_t(gray));
    hash=(hash^gray)*16777619u;
  }
  auto o=object(e);
  put(e,o,"pixels",number(e,double(depth.depth_mm.size())));
  put(e,o,"zeroPixels",number(e,zero));put(e,o,"belowPreviewPixels",number(e,below));
  put(e,o,"inPreviewPixels",number(e,in_range));put(e,o,"abovePreviewPixels",number(e,above));
  put(e,o,"minNonZeroMm",number(e,min_mm==65536?0:min_mm));put(e,o,"maxMm",number(e,max_mm));
  napi_value samples;napi_create_array_with_length(e,5,&samples);
  const size_t w=size_t(depth.width),h=size_t(depth.height);
  const size_t indices[]={0,w-1,(h/2)*w+w/2,(h-1)*w,h*w-1};
  for(uint32_t i=0;i<5;++i)napi_set_element(e,samples,i,number(e,depth.depth_mm[indices[i]]));
  put(e,o,"samplesMm",samples);
  put(e,o,"previewPixels",number(e,double(rgba.size()/4)));
  put(e,o,"previewNonBlackPixels",number(e,non_black));
  put(e,o,"previewMinGray",number(e,min_gray));put(e,o,"previewMaxGray",number(e,max_gray));
  put(e,o,"previewGrayHash",number(e,hash));return o;
}
struct Api {
  std::shared_ptr<HarmonyUsbBridge> bridge=std::make_shared<HarmonyUsbBridge>();
  std::shared_ptr<HarmonyCs30SensorAdapter> camera;
  std::function<std::shared_ptr<Engine>()> get_engine;
  std::function<void()> reset_interaction;
  std::function<Status(Engine&, const FrameBundle&)> capture;
  napi_threadsafe_function dispatcher=nullptr;
  std::mutex lifecycle;
  std::condition_variable task_done;
  bool task_running=false;
  std::mutex mutex;
  CameraStatus status{CameraCode::kOk,"未连接"};
  std::string diagnostics;
  bool receiving=false;
  std::shared_ptr<const FrameBundle> preview;
  uint64_t preview_epoch=0;
  bool preview_requested=true;
  uint64_t received_frames=0,capture_frame_id=0,preview_copies=0;
  int64_t last_capture_ns=0,last_diagnostics_ns=0,last_depth_diagnostics_ns=0;
  std::atomic<bool> busy{false};
  std::atomic<bool> closing{false};
  CameraStreamProfile profile;
  void update(CameraStatus s,bool frames=false,std::string details={}){
    std::lock_guard<std::mutex> lock(mutex);status=std::move(s);receiving=frames;
    if(!frames){finding::frames().clear();stop_rotation_frames();preview.reset();preview_requested=true;}
    if(!details.empty())diagnostics=std::move(details);
  }
  void reset_preview(){
    std::lock_guard<std::mutex> lock(mutex);
    reset_rotation_frames();
    finding::frames().clear();
    preview.reset();receiving=false;++preview_epoch;
    preview_requested=true;received_frames=0;capture_frame_id=0;preview_copies=0;
    last_capture_ns=0;last_diagnostics_ns=0;last_depth_diagnostics_ns=0;
  }
};
using Handle=std::shared_ptr<Api>;
Handle api_arg(napi_env e,napi_callback_info i,size_t& n,napi_value* values) {
  void* data=nullptr;napi_get_cb_info(e,i,&n,values,nullptr,&data);
  return *static_cast<Handle*>(data);
}
napi_value result(napi_env e,const CameraStatus& status) {
  auto o=object(e);put(e,o,"code",number(e,int(status.code)));put(e,o,"message",text(e,status.message));return o;
}
void dispatch_js(napi_env e,napi_value callback,void*,void* data) {
  std::unique_ptr<HarmonyUsbCommand> request(static_cast<HarmonyUsbCommand*>(data));
  if(!e || !callback)return;
  auto o=object(e);const auto& c=*request;
  put(e,o,"requestId",number(e,double(c.request_id)));
  put(e,o,"operation",number(e,int(c.operation)));put(e,o,"deviceId",text(e,c.device_id));
  napi_value flag;
  napi_get_boolean(e,c.native_released,&flag);put(e,o,"nativeReleased",flag);
  napi_get_boolean(e,c.device_removed,&flag);put(e,o,"deviceRemoved",flag);
  napi_value ignored;napi_call_function(e,empty(e),callback,1,&o,&ignored);
}
napi_value set_handler(napi_env e,napi_callback_info i) {
  size_t n=1;napi_value args[1];auto api=api_arg(e,i,n,args);
  napi_valuetype type;if(n<1 || napi_typeof(e,args[0],&type)!=napi_ok || type!=napi_function){napi_throw_type_error(e,nullptr,"需要 USB 系统处理函数");return nullptr;}
  if(api->dispatcher)return empty(e);
  const auto created=napi_create_threadsafe_function(e,args[0],nullptr,text(e,"CS30 USB system operations"),8,1,
      nullptr,nullptr,nullptr,dispatch_js,&api->dispatcher);
  if(created!=napi_ok){napi_throw_error(e,nullptr,"无法创建 USB 系统桥接");return nullptr;}
  // The USB bridge must not keep the application alive after its environment exits.
  napi_unref_threadsafe_function(e,api->dispatcher);
  std::weak_ptr<Api> weak=api;
  api->bridge->set_dispatcher([weak](const HarmonyUsbCommand& command) {
    auto api=weak.lock();if(!api)return false;
    std::lock_guard<std::mutex> lifetime(api->lifecycle);
    if(api->closing || !api->dispatcher)return false;
    auto request=std::make_unique<HarmonyUsbCommand>(command);
    if(napi_call_threadsafe_function(api->dispatcher,request.get(),napi_tsfn_nonblocking)!=napi_ok)return false;
    request.release();return true;
  });
  return empty(e);
}
napi_value complete_usb(napi_env e,napi_callback_info i) {
  size_t n=5;napi_value args[5];auto api=api_arg(e,i,n,args);uint64_t id=0,code=0;
  std::string message;const uint8_t* p=nullptr;size_t size=0;bool is_array=false;
  if(n<5 || !integer(e,args[0],id) || !integer(e,args[1],code) || code>int(CameraCode::kIoError) ||
      !string_arg(e,args[2],message) || !bytes(e,args[3],p,size) || size>65535 ||
      napi_is_array(e,args[4],&is_array)!=napi_ok || !is_array) {
    napi_throw_type_error(e,nullptr,"USB 完成结果参数错误");return nullptr;
  }
  HarmonyUsbReply reply;if(size)reply.data.assign(p,p+size);
  if(size==sizeof(int32_t)){int32_t fd=-1;std::memcpy(&fd,p,sizeof(fd));reply.fd=fd;}
  uint32_t count=0;napi_get_array_length(e,args[4],&count);
  if(count>128){napi_throw_range_error(e,nullptr,"USB 设备列表过长");return nullptr;}
  for(uint32_t k=0;k<count;++k) {
    napi_value d=nullptr,v=nullptr,allowed=nullptr;
    napi_valuetype type=napi_undefined;
    if(napi_get_element(e,args[4],k,&d)!=napi_ok || napi_typeof(e,d,&type)!=napi_ok || type!=napi_object ||
        napi_get_named_property(e,d,"id",&v)!=napi_ok || napi_get_named_property(e,d,"authorized",&allowed)!=napi_ok) {
      napi_throw_type_error(e,nullptr,"USB 设备条目必须包含 id 和 authorized");return nullptr;
    }
    CameraUsbDevice device;
    if(!string_arg(e,v,device.id) || napi_get_value_bool(e,allowed,&device.authorized)!=napi_ok){napi_throw_type_error(e,nullptr,"USB 设备条目错误");return nullptr;}
    reply.devices.push_back(std::move(device));
  }
  api->bridge->complete(id,{CameraCode(code),std::move(message)},std::move(reply));return empty(e);
}
struct Work {
  Handle api;napi_threadsafe_function completion=nullptr;napi_deferred deferred=nullptr;
  std::string operation,id;bool color=true;CameraStatus status;
};
void execute(napi_env,void* value) {
  auto& job=*static_cast<Work*>(value);auto api=job.api;
  try {
    const auto engine=api->get_engine();
    if(!engine){job.status={CameraCode::kInvalidState,"核心尚未初始化"};api->update(job.status);return;}
    const bool connecting=job.operation=="connect" || job.operation=="connectFd";
    if(!api->camera && !connecting){
      job.status=job.operation=="start"?CameraStatus{CameraCode::kInvalidState,"请先连接相机"}:CameraStatus{};
      if(!job.status)api->update(job.status);
      return;
    }
    if(!api->camera) {
      auto transport=std::make_unique<HarmonyFdUsbTransport>(api->bridge);
      std::weak_ptr<Api> weak=api;
      api->camera=std::make_shared<HarmonyCs30SensorAdapter>(std::move(transport),
          [weak,engine,capture=api->capture](const FrameBundle& f){
            const auto s=capture?capture(*engine,f):engine->submit_frame(f);
            if(auto api=weak.lock()){
              bool refresh_diagnostics=false;
              {
                std::lock_guard<std::mutex> lock(api->mutex);
                refresh_diagnostics=api->last_diagnostics_ns==0 ||
                    f.depth.capture_time_ns-api->last_diagnostics_ns>=1000000000LL;
                if(refresh_diagnostics)api->last_diagnostics_ns=f.depth.capture_time_ns;
              }
              const auto details=refresh_diagnostics?api->camera->diagnostics():std::string{};
              std::lock_guard<std::mutex> lock(api->mutex);
              if(s){
                ++api->received_frames;api->capture_frame_id=f.depth.frame_id;
                finding::frames().offer(f);
                api->last_capture_ns=f.depth.capture_time_ns;
                // Demand driven, one retained capture group. Paused/slow UI
                // does not force a full depth+JPEG allocation for every frame.
                if(api->preview_requested){
                  api->preview=std::make_shared<const FrameBundle>(f);
                  api->preview_requested=false;++api->preview_copies;
                }
                if(!api->receiving)api->status={CameraCode::kOk,f.color?"正在接收深度和彩色":"正在接收深度"};
              } else {
                finding::frames().clear();api->status={CameraCode::kStreamInterrupted,s.message};api->preview.reset();api->preview_requested=true;
              }
              api->receiving=bool(s);
              publish_rotation_frame(f.depth.frame_id, f.depth.capture_time_ns, bool(s));
              if(refresh_diagnostics)api->diagnostics=details;
            }
          },[weak,engine]{engine->reset_stream();if(auto api=weak.lock()) {
            if(api->reset_interaction)api->reset_interaction();api->reset_preview();
          }});
    }
    auto& camera=*api->camera;
    if(connecting || job.operation=="start")api->update({CameraCode::kOk,"已发起取流，等待完整帧和标定"});
    if(connecting) {
      job.status=camera.close_device();
      std::vector<std::string> ids;
      if(job.status)job.status=camera.find_devices(ids);
      if(job.status)job.status=camera.open_device(job.id,[weak=std::weak_ptr<Api>(api)](const CameraStatus& s){
        if(auto api=weak.lock())api->update(s,false,api->camera->diagnostics());
      });
      api->profile={job.color?CameraStreamMode::kDepthRgb:CameraStreamMode::kDepth,{640,480},std::nullopt};
      if(job.color)api->profile.color=CameraResolution{960,540};
      if(job.status)job.status=camera.start_streaming(api->profile);
    } else if(job.operation=="stop") job.status=camera.stop_streaming();
    else if(job.operation=="start") job.status=camera.start_streaming(api->profile);
    else if(job.operation=="close") job.status=camera.close_device();
    else job.status={CameraCode::kInvalidState,"未知采集操作"};
    if(!job.status && connecting)camera.close_device();
  } catch(const std::exception& error){job.status={CameraCode::kIoError,error.what()};}
  if(!job.status)api->update(job.status);
  else if(job.operation=="close" || job.operation=="stop")api->update({CameraCode::kOk,job.operation=="close"?"未连接":"已停止取流，设备保持打开"});
  else {
    std::shared_ptr<const CameraCalibration> calibration;
    const auto status=api->camera->get_calibration(calibration);
    if(!status){std::lock_guard<std::mutex> lock(api->mutex);if(api->status.code==CameraCode::kOk)api->status=status;}
  }
}
void finished(napi_env e,napi_status status,void* value) {
  std::unique_ptr<Work> job(static_cast<Work*>(value));job->api->busy=false;
  if(status!=napi_ok)job->status={CameraCode::kIoError,"原生相机任务被取消"};
  if(!job->api->closing)napi_resolve_deferred(e,job->deferred,result(e,job->status));
}
void complete_operation(napi_env e,napi_value,void*,void* value) {
  if(e)finished(e,napi_ok,value);
  else {
    std::unique_ptr<Work> job(static_cast<Work*>(value));
    job->api->busy=false;
  }
}
napi_value operation(napi_env e,napi_callback_info i) {
  size_t n=3;napi_value args[3];auto api=api_arg(e,i,n,args);
  auto job=std::make_unique<Work>();job->api=api;
  if(n<3 || !string_arg(e,args[0],job->operation) || !string_arg(e,args[1],job->id) ||
      napi_get_value_bool(e,args[2],&job->color)!=napi_ok){napi_throw_type_error(e,nullptr,"相机操作参数错误");return nullptr;}
  napi_value promise;napi_create_promise(e,&job->deferred,&promise);
  if(api->closing){napi_resolve_deferred(e,job->deferred,result(e,{CameraCode::kInvalidState,"相机环境正在退出"}));return promise;}
  if(job->operation!="connect" && job->operation!="connectFd" && job->operation!="start" &&
      job->operation!="stop" && job->operation!="close") {
    napi_resolve_deferred(e,job->deferred,result(e,{CameraCode::kInvalidState,"未知采集操作"}));return promise;
  }
  if(api->busy.exchange(true)) {napi_resolve_deferred(e,job->deferred,result(e,{CameraCode::kInvalidState,"相机正在处理另一个操作"}));return promise;}
  // ImageKit also uses asynchronous system work. Camera stop/reconnect must
  // not queue behind stalled image jobs in the shared libuv worker pool.
  if(napi_create_threadsafe_function(e,nullptr,nullptr,text(e,"CS30 capture completion"),1,1,
      nullptr,nullptr,nullptr,complete_operation,&job->completion)!=napi_ok) {
    api->busy=false;napi_resolve_deferred(e,job->deferred,result(e,{CameraCode::kIoError,"无法创建采集任务"}));return promise;
  }
  // Outstanding work keeps its completion alive. Unref here lets the runtime
  // destroy the environment while the native thread is still using Node-API.
  {std::lock_guard<std::mutex> lifetime(api->lifecycle);api->task_running=true;}
  try {
    auto* raw=job.get();
    std::thread([raw] {
      auto api=raw->api;const auto completion=raw->completion;
      try { execute(nullptr,raw); }
      catch(...) { raw->status={CameraCode::kIoError,"原生相机任务异常"}; }
      {
        std::lock_guard<std::mutex> lifetime(api->lifecycle);
        if(api->closing || napi_call_threadsafe_function(completion,raw,napi_tsfn_nonblocking)!=napi_ok) {
          api->busy=false;delete raw;
        }
        napi_release_threadsafe_function(completion,napi_tsfn_release);
        api->task_running=false;
      }
      api->task_done.notify_all();
    }).detach();
  } catch(const std::exception& error) {
    {std::lock_guard<std::mutex> lifetime(api->lifecycle);api->task_running=false;}
    api->task_done.notify_all();
    api->busy=false;napi_release_threadsafe_function(job->completion,napi_tsfn_abort);
    napi_resolve_deferred(e,job->deferred,result(e,{CameraCode::kIoError,error.what()}));return promise;
  }
  job.release();return promise;
}
napi_value rotation_snapshot(napi_env env, napi_callback_info) {
  return text(env, harmony_rotation_snapshot(monotonic_now_ns()));
}
napi_value camera_status(napi_env e,napi_callback_info i) {
  size_t n=0;auto api=api_arg(e,i,n,nullptr);std::lock_guard<std::mutex> lock(api->mutex);
  auto o=result(e,api->status);napi_value b;napi_get_boolean(e,api->receiving,&b);put(e,o,"receiving",b);
  put(e,o,"transport",text(e,"fd"));
  put(e,o,"previewEpoch",number(e,double(api->preview_epoch)));
  put(e,o,"receivedFrames",number(e,double(api->received_frames)));
  put(e,o,"captureFrameId",number(e,double(api->capture_frame_id)));
  put(e,o,"previewCopies",number(e,double(api->preview_copies)));
  put(e,o,"lastFrameAgeMs",number(e,api->last_capture_ns?
      double(monotonic_now_ns()-api->last_capture_ns)/1000000.0:-1));
  put(e,o,"diagnostics",text(e,api->diagnostics+"；"+api->bridge->receive_diagnostics()));return o;
}
napi_value camera_preview(napi_env e,napi_callback_info i) {
  const auto preview_started=monotonic_now_ns();
  size_t n=2;napi_value args[2];auto api=api_arg(e,i,n,args);uint64_t after=0,channels=3;
  if(n<1 || !integer(e,args[0],after) || (n>1 && (!integer(e,args[1],channels) || channels<1 || channels>3))){
    napi_throw_type_error(e,nullptr,"预览需要上次显示的帧号");return nullptr;
  }
  std::shared_ptr<const FrameBundle> frame;uint64_t epoch=0;bool inspect_depth=false;
  {
    std::lock_guard<std::mutex> lock(api->mutex);
    api->preview_requested=true;
    if(!api->receiving || !api->preview || api->preview->depth.frame_id<=after)return empty(e);
    frame=api->preview;epoch=api->preview_epoch;
    if ((channels&1) && frame->color) {
      auto& q=finding::frames();
      std::lock_guard<std::mutex> guard(q.mutex);
      if (q.preview!=frame) { q.previous=q.preview; q.preview=frame; }
    }
    if((channels&2) && (api->last_depth_diagnostics_ns==0 ||
        preview_started-api->last_depth_diagnostics_ns>=5000000000LL)){
      inspect_depth=true;api->last_depth_diagnostics_ns=preview_started;
    }
  }
  const auto& depth=frame->depth;
  // 320x240 preview, fixed 0.1-5 m scale: invalid black, near bright,
  // far dark. This is visualization only; the perception input is unchanged.
  const int step=(depth.width+319)/320;
  const int w=(depth.width+step-1)/step,h=(depth.height+step-1)/step;
  std::vector<uint8_t> rgba;
  if(channels&2)rgba.resize(size_t(w)*h*4);
  if(channels&2)for(int y=0;y<h;++y)for(int x=0;x<w;++x){
    const uint32_t mm=depth.depth_mm[size_t(y*step)*depth.width+x*step];
    const uint8_t gray=mm>=100 && mm<=5000?uint8_t(255-(mm-100)*223/4900):0;
    const size_t at=(size_t(y)*w+x)*4;
    rgba[at]=rgba[at+1]=rgba[at+2]=gray;rgba[at+3]=255;
  }
  auto o=object(e);put(e,o,"epoch",number(e,double(epoch)));
  put(e,o,"frameId",number(e,double(depth.frame_id)));
  put(e,o,"depthWidth",number(e,w));put(e,o,"depthHeight",number(e,h));
  put(e,o,"depthRgba",buffer(e,rgba));
  if(inspect_depth)put(e,o,"depthDiagnostics",depth_diagnostics(e,depth,rgba));
  put(e,o,"colorWidth",number(e,frame->color?frame->color->resolution.width:0));
  put(e,o,"colorHeight",number(e,frame->color?frame->color->resolution.height:0));
  if((channels&1) && frame->color)put(e,o,"colorJpeg",buffer(e,frame->color->jpeg));
  else put(e,o,"colorJpeg",buffer(e,{}));
  const auto preview_finished=monotonic_now_ns();
  put(e,o,"captureAgeMs",number(e,double(preview_finished-depth.capture_time_ns)/1000000.0));
  put(e,o,"nativePreviewMs",number(e,double(preview_finished-preview_started)/1000000.0));
  return o;
}
} // namespace

void register_camera_api(napi_env env,napi_value exports,std::function<std::shared_ptr<lingtouch::Engine>()> getter,
    std::function<void()> reset_interaction,
    std::function<lingtouch::Status(lingtouch::Engine&, const lingtouch::FrameBundle&)> capture) {
  auto* handle=new Handle(std::make_shared<Api>());(*handle)->get_engine=std::move(getter);
  (*handle)->reset_interaction=std::move(reset_interaction);
  (*handle)->capture=std::move(capture);
  // Forced Worker termination also needs to wait for native producers. Abort
  // the bridge first, then wait off the ArkTS loop; USB dispatch cannot deadlock
  // the loop that would otherwise have to complete the aborted request.
  const auto cleanup=napi_add_async_cleanup_hook(env,[](napi_async_cleanup_hook_handle hook,void* data){
    auto* handle=static_cast<Handle*>(data);auto api=*handle;
    {
      std::lock_guard<std::mutex> lifetime(api->lifecycle);
      api->closing=true;
      if(api->dispatcher){napi_release_threadsafe_function(api->dispatcher,napi_tsfn_abort);api->dispatcher=nullptr;}
    }
    api->bridge->abort();
    auto finish=[api,handle,hook]{
      {std::unique_lock<std::mutex> lifetime(api->lifecycle);
        api->task_done.wait(lifetime,[&]{return !api->task_running;});}
      try { if(api->camera)api->camera->close_device(); } catch(...) {}
      delete handle;
      napi_remove_async_cleanup_hook(hook);
    };
    try {std::thread(finish).detach();} catch(...) {finish();}
  },handle,nullptr);
  if(cleanup!=napi_ok){delete handle;napi_throw_error(env,nullptr,"无法注册相机异步清理");return;}
  napi_property_descriptor properties[]={
    {"cameraSetUsbHandler",nullptr,set_handler,nullptr,nullptr,nullptr,napi_default,handle},
    {"cameraCompleteUsb",nullptr,complete_usb,nullptr,nullptr,nullptr,napi_default,handle},
    {"cameraOperation",nullptr,operation,nullptr,nullptr,nullptr,napi_default,handle},
    {"rotationSnapshot",nullptr,rotation_snapshot,nullptr,nullptr,nullptr,napi_default,handle},
    {"cameraStatus",nullptr,camera_status,nullptr,nullptr,nullptr,napi_default,handle},
    {"cameraPreview",nullptr,camera_preview,nullptr,nullptr,nullptr,napi_default,handle}
  };
  napi_define_properties(env,exports,sizeof(properties)/sizeof(properties[0]),properties);
}
