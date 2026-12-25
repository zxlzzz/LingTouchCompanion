#include "find_frames.h"
#include "edge_backend.h"
// ArkTS（import core from 'libentry.so'）↔ 核心。只做转换，不放业务逻辑。
//
// 主应用使用 camera_napi 的异步 SensorAdapter 接口。以下旧协议接口保留供离线工具验证。
#include "napi/native_api.h"
#include "camera_napi.h"
#include "harmony_rotation.h"
#include "napi_bytes.h"
#include "interaction_napi.h"
#include "recording_napi.h"

#include <cstdint>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../../../../../common/imu_input.h"
#include "../../../../../common/debug_recording.h"
#include "lingtouch/config.h"
#include "lingtouch/engine.h"
#include "lingtouch/perception/cs30_protocol.h"
#include "lingtouch/perception/pipeline.h"
#include "lingtouch/report_json.h"
#ifdef LINGTOUCH_HARMONY_LIBUSB
#include "lingtouch/perception/cs30_libusb_source.h"
#endif

using namespace lingtouch;

namespace {

std::mutex g_mutex;
std::shared_ptr<Engine> g_engine;
std::shared_ptr<Interaction> g_interaction;
ImuInput g_imu;
std::shared_ptr<DebugRecording> g_recording=std::make_shared<DebugRecording>();
std::string g_last_error;
#ifdef LINGTOUCH_HARMONY_LIBUSB
std::unique_ptr<Cs30LibusbSource> g_libusb;
std::vector<std::string> g_libusb_log;
#endif

napi_value str(napi_env env, const std::string& s) {
  napi_value v;
  napi_create_string_utf8(env, s.c_str(), s.size(), &v);
  return v;
}

napi_value num(napi_env env, double d) {
  napi_value v;
  napi_create_double(env, d, &v);
  return v;
}

napi_value boolean(napi_env env, bool b) {
  napi_value v;
  napi_get_boolean(env, b, &v);
  return v;
}

napi_value undefined(napi_env env) {
  napi_value v;
  napi_get_undefined(env, &v);
  return v;
}

void set(napi_env env, napi_value obj, const char* key, napi_value value) {
  napi_set_named_property(env, obj, key, value);
}

bool get_args(napi_env env, napi_callback_info info, size_t expected, napi_value* argv) {
  size_t argc = expected;
  if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok || argc < expected) {
    napi_throw_error(env, nullptr, "参数个数不对");
    return false;
  }
  return true;
}

bool get_double(napi_env env, napi_value v, double* out) { return napi_get_value_double(env, v, out) == napi_ok; }
// Pin the exact preview capture before asynchronous single-frame inference.
napi_value TrialPin(napi_env e,napi_callback_info info) {
  napi_value args[2]; double id=0; void* data=nullptr; size_t size=0;
  if (!get_args(e,info,2,args) || !get_double(e,args[0],&id) ||
      napi_get_arraybuffer_info(e,args[1],&data,&size)!=napi_ok || !data) return boolean(e,false);
  std::shared_ptr<Engine> engine;
  { std::lock_guard<std::mutex> lock(g_mutex); engine=g_engine; }
  if (!engine) return boolean(e,false);
  const auto grid=engine->latest_grid();
  auto& q=finding::frames();
  std::lock_guard<std::mutex> lock(q.mutex);
  q.trial.reset();
  for (const auto& f : {q.preview,q.previous}) {
    if (!f || double(f->depth.frame_id)!=id || !f->color ||
        f->color->jpeg.size()!=size || std::memcmp(f->color->jpeg.data(),data,size)!=0) continue;
    q.trial=f;
    q.trial_ground={};
    if (std::abs(grid.capture_time_ns-f->depth.capture_time_ns)<150000000)
      q.trial_ground=grid.ground;
    return boolean(e,true);
  }
  return boolean(e,false);
}

napi_value TrialRange(napi_env e,napi_callback_info info) {
  napi_value args[4]; finding::Box b{};
  if (!get_args(e,info,4,args) || !get_double(e,args[0],&b.x) || !get_double(e,args[1],&b.y) ||
      !get_double(e,args[2],&b.w) || !get_double(e,args[3],&b.h)) return num(e,0);
  auto& q=finding::frames();
  std::shared_ptr<const FrameBundle> frame;
  GroundEstimate ground;
  { std::lock_guard<std::mutex> lock(q.mutex); frame=std::move(q.trial); ground=q.trial_ground; }
  finding::Hit hit{}; FindUpdate update{};
  if (!frame || !finding::sample(*frame,b,hit) || !finding::horizontal(hit,ground,update)) return num(e,0);
  return num(e,std::lround(update.distance_m*100));
}

napi_value FindTake(napi_env e,napi_callback_info) {
  std::shared_ptr<Interaction> interaction;
  std::shared_ptr<Engine> current_engine;
  { std::lock_guard<std::mutex> lock(g_mutex); interaction = g_interaction; current_engine = g_engine; }
  if(!interaction || !current_engine)return undefined(e);
  auto state=interaction->state();
  if(state.mode!=ViewMode::kFind)return undefined(e);
  auto& q=finding::frames();
  auto grid=current_engine->latest_grid();
  std::lock_guard<std::mutex> lock(q.mutex);
  if(q.active)return undefined(e);
  if(!q.pending || monotonic_now_ns()-q.pending->depth.capture_time_ns>500000000){
    q.pending.reset(); q.requested=true; return undefined(e);
  }
  q.active=std::move(q.pending);
  q.target=state.find_target;
  q.ground={};
  if(std::abs(grid.capture_time_ns-q.active->depth.capture_time_ns)<150000000)
    q.ground=grid.ground;
  const auto& jpeg=q.active->color->jpeg;
  napi_value v;void* dst=nullptr;
  if(napi_create_arraybuffer(e,jpeg.size(),&dst,&v)!=napi_ok || !dst){
    q.active.reset(); return undefined(e);
  }
  std::memcpy(dst,jpeg.data(),jpeg.size());
  return v;
}
#if defined(LINGTOUCH_HARMONY_EDGE) || defined(EDGE_HOST_TEST)
struct FindJob {
  napi_async_work work{};
  napi_deferred promise{};
  std::shared_ptr<Interaction> interaction;
  std::shared_ptr<const FrameBundle> frame;
  GroundEstimate ground;
  Config config;
  RgbaImage color;
  std::string directory, target, error;
  uint64_t generation = 0;
  FindDiagnostics diagnostics;
  FindUpdate update;
  bool single = false;
};

std::mutex g_find_worker_mutex;
std::unique_ptr<FindView> g_find_view;
std::string g_find_directory;
uint64_t g_find_generation = 0;

void ExecuteFind(napi_env, void* data) {
  auto& job = *static_cast<FindJob*>(data);
  std::lock_guard<std::mutex> serial(g_find_worker_mutex);
  if (!g_find_view || g_find_directory != job.directory || g_find_generation != job.generation) {
    auto view = make_find_view(job.config, make_harmony_lite_backend);
    const auto loaded = view->load(job.directory);
    if (!loaded) { job.error = loaded.message; return; }
    g_find_view = std::move(view);
    g_find_directory = job.directory;
    g_find_generation = job.generation;
  }
  const auto started = g_find_view->start(job.target);
  if (!started) { job.error = started.message; return; }
  if (job.single) g_find_view->reset();
  auto result = g_find_view->process(*job.frame, job.color, job.ground, &job.diagnostics);
  if (job.single) g_find_view->reset();
  if (!result) { job.error = result.error(); return; }
  job.update = result.value();
  const auto& d = job.diagnostics;
  if (job.single && d.candidate) {
    finding::Hit hit{};
    if (finding::sample(*job.frame,{d.center_x,d.center_y,d.box_w,d.box_h},hit) &&
        finding::horizontal(hit,job.ground,job.update))
      job.update.state = FindState::kLocated;
  }
}

void CompleteFind(napi_env env, napi_status status, void* data) {
  std::unique_ptr<FindJob> job(static_cast<FindJob*>(data));
  auto& frames = finding::frames();
  {
    std::lock_guard<std::mutex> lock(frames.mutex);
    const auto state = job->interaction->state();
    if (status != napi_ok || frames.generation != job->generation ||
        (!job->single && (state.mode != ViewMode::kFind || state.find_target != job->target ||
        monotonic_now_ns()-job->frame->depth.capture_time_ns > 3000000000LL))) {
      std::lock_guard<std::mutex> worker(g_find_worker_mutex);
      if (g_find_generation == job->generation) g_find_view.reset();
      napi_resolve_deferred(env,job->promise,str(env,"已失效"));
    } else if (!job->error.empty()) {
      napi_reject_deferred(env,job->promise,str(env,job->error));
    } else {
      if (job->single) {
        const auto& d = job->diagnostics;
        const auto score = std::to_string(std::lround(d.score*100)) + "%";
        std::string report = d.candidate
            ? "找到 " + job->target + "，置信度 " + score + "，" +
                (d.center_x<0.4 ? "左" : d.center_x>0.6 ? "右" : "中")
            : "未找到 " + job->target + "（最高置信度 " + score + "）";
        if (d.candidate && job->update.state == FindState::kLocated)
          report += "，水平距离 " + std::to_string(std::lround(job->update.distance_m*100)) + " cm";
        napi_resolve_deferred(env,job->promise,str(env,report));
      } else {
        job->interaction->find(job->update);
        const auto& diag = job->diagnostics;
        std::string report = diag.model + " · " + diag.detail + " · " +
            std::to_string(std::lround(diag.infer_ms)) + " ms";
        if (job->update.state == FindState::kLocated || job->update.state == FindState::kReachable) {
          report += " · 水平距离 " + std::to_string(std::lround(job->update.distance_m*100)) + " cm";
          if (job->update.state == FindState::kReachable) report += " · 近距点位";
        }
        napi_resolve_deferred(env,job->promise,str(env,report));
      }
    }
  }
  napi_delete_async_work(env,job->work);
}

napi_value QueueFind(napi_env env, napi_callback_info info, bool single) {
  napi_value args[5], promise, label;
  if (!get_args(env,info,single ? 5 : 4,args)) return nullptr;
  auto job = std::make_unique<FindJob>();
  job->single = single;
  if (single) {
    char target[256]; size_t count=0;
    if (napi_get_value_string_utf8(env,args[4],target,sizeof(target),&count)!=napi_ok ||
        count==0 || count>=sizeof(target)-1) {
      napi_throw_type_error(env,nullptr,"无效寻物目标");
      return nullptr;
    }
    job->target.assign(target,count);
  }
  int32_t width = 0, height = 0;
  void* pixels = nullptr;
  size_t size = 0, length = 0;
  if (napi_get_value_int32(env,args[1],&width)!=napi_ok ||
      napi_get_value_int32(env,args[2],&height)!=napi_ok ||
      width<=0 || height<=0 || width>4096 || height>4096 ||
      napi_get_arraybuffer_info(env,args[0],&pixels,&size)!=napi_ok ||
      !pixels || size != size_t(width)*height*4 ||
      napi_get_value_string_utf8(env,args[3],nullptr,0,&length)!=napi_ok ||
      length==0 || length>4096) {
    napi_throw_type_error(env,nullptr,"Invalid find frame");
    return nullptr;
  }
  std::vector<char> directory(length+1);
  if (napi_get_value_string_utf8(env,args[3],directory.data(),directory.size(),&length)!=napi_ok) return nullptr;
  job->directory.assign(directory.data(),length);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    job->interaction = g_interaction;
  }
  auto config = default_config();
  if (!job->interaction || !config) {
    napi_throw_error(env,nullptr,"Find engine is unavailable");
    return nullptr;
  }
  job->config = config.value();
  auto& frames = finding::frames();
  {
    std::lock_guard<std::mutex> lock(frames.mutex);
    auto& frame = single ? frames.trial : frames.active;
    if (!frame) {
      napi_create_promise(env,&job->promise,&promise);
      napi_resolve_deferred(env,job->promise,str(env,"已失效"));
      return promise;
    }
    job->frame = std::move(frame);
    job->generation = frames.generation;
    job->ground = single ? frames.trial_ground : frames.ground;
    if (!single) {
      job->target = frames.target;
      frames.requested = true;
    }
  }
  const auto* source = static_cast<const uint8_t*>(pixels);
  job->color = {width,height,std::vector<uint8_t>(source,source+size)};
  napi_create_string_utf8(env,"FindProcess",NAPI_AUTO_LENGTH,&label);
  if (napi_create_promise(env,&job->promise,&promise)!=napi_ok ||
      napi_create_async_work(env,nullptr,label,ExecuteFind,CompleteFind,job.get(),&job->work)!=napi_ok ||
      napi_queue_async_work(env,job->work)!=napi_ok) {
    if (job->work) napi_delete_async_work(env,job->work);
    napi_throw_error(env,nullptr,"Cannot queue FindView");
    return nullptr;
  }
  job.release();
  return promise;
}
#endif

napi_value FindProcess(napi_env env, napi_callback_info info) { return QueueFind(env,info,false); }
napi_value FindSingle(napi_env env, napi_callback_info info) { return QueueFind(env,info,true); }

struct OcrJob {
  napi_async_work work{};
  napi_deferred promise{};
  RgbaImage image;
  std::string directory, error, text;
};

void ExecuteOcr(napi_env, void* data) {
  auto& job=*static_cast<OcrJob*>(data);
  static std::mutex mutex;
  static std::unique_ptr<TextReader> reader;
  static std::string directory;
  std::lock_guard<std::mutex> guard(mutex);
  try {
    if (!reader || directory!=job.directory) {
      auto next=make_text_reader(make_harmony_lite_backend);
      const auto status=next->load(job.directory);
      if (!status) { job.error=status.message; return; }
      reader=std::move(next);
      directory=job.directory;
    }
    const auto result=reader->read(job.image);
    if (!result) { job.error=result.error(); return; }
    for (const auto& line : result.value()) {
      if (!job.text.empty()) job.text+='\n';
      job.text+=line.text;
    }
  } catch (const std::exception& e) { job.error=e.what(); }
}

void CompleteOcr(napi_env env,napi_status status,void* data) {
  std::unique_ptr<OcrJob> job(static_cast<OcrJob*>(data));
  if (status!=napi_ok || !job->error.empty())
    napi_reject_deferred(env,job->promise,str(env,job->error.empty() ? "OCR 已取消" : job->error));
  else napi_resolve_deferred(env,job->promise,str(env,job->text));
  napi_delete_async_work(env,job->work);
}

napi_value ReadText(napi_env env,napi_callback_info info) {
  napi_value args[4], label, promise;
  if (!get_args(env,info,4,args)) return nullptr;
  int32_t width=0,height=0;
  void* pixels=nullptr;
  size_t size=0,length=0;
  if (napi_get_value_int32(env,args[1],&width)!=napi_ok ||
      napi_get_value_int32(env,args[2],&height)!=napi_ok ||
      width<=0 || height<=0 || width>4096 || height>4096 ||
      napi_get_arraybuffer_info(env,args[0],&pixels,&size)!=napi_ok || !pixels ||
      size!=size_t(width)*height*4 ||
      napi_get_value_string_utf8(env,args[3],nullptr,0,&length)!=napi_ok || length==0 || length>4096) {
    napi_throw_type_error(env,nullptr,"Invalid OCR request");
    return nullptr;
  }
  auto job=std::make_unique<OcrJob>();
  std::vector<char> directory(length+1);
  if (napi_get_value_string_utf8(env,args[3],directory.data(),directory.size(),&length)!=napi_ok) return nullptr;
  job->directory.assign(directory.data(),length);
  const auto* first=static_cast<const uint8_t*>(pixels);
  job->image={width,height,std::vector<uint8_t>(first,first+size)};
  napi_create_string_utf8(env,"ReadText",NAPI_AUTO_LENGTH,&label);
  if (napi_create_promise(env,&job->promise,&promise)!=napi_ok ||
      napi_create_async_work(env,nullptr,label,ExecuteOcr,CompleteOcr,job.get(),&job->work)!=napi_ok ||
      napi_queue_async_work(env,job->work)!=napi_ok) {
    if (job->work) napi_delete_async_work(env,job->work);
    napi_throw_error(env,nullptr,"Cannot queue OCR");
    return nullptr;
  }
  job.release();
  return promise;
}

napi_value FindReset(napi_env e,napi_callback_info){
  std::shared_ptr<Interaction> interaction;
  { std::lock_guard<std::mutex> lock(g_mutex); interaction = g_interaction; }
  finding::frames().clear();
#if defined(LINGTOUCH_HARMONY_EDGE) || defined(EDGE_HOST_TEST)
  // An active worker owns the backend until its completion callback.
  std::unique_lock<std::mutex> worker(g_find_worker_mutex, std::try_to_lock);
  if (worker.owns_lock()) g_find_view.reset();
#endif
  if(interaction){
    auto s=interaction->state();
    if(s.mode==ViewMode::kFind){
      FindUpdate u;u.target=s.find_target;u.capture_time_ns=monotonic_now_ns();
      interaction->find(u);
    }
  }
  return undefined(e);
}
// ArrayBuffer 或 TypedArray（Uint8Array 等）→ 指针和字节数，不拷贝
bool get_bytes(napi_env env, napi_value v, const uint8_t** data, size_t* size) {
  return lingtouch_napi_bytes(env, v, data, size);
}

Engine* engine(napi_env env) {
  if (!g_engine) napi_throw_error(env, nullptr, "核心还没初始化，先调用 init()");
  return g_engine.get();
}

// init(): string —— 空串表示成功
napi_value Init(napi_env env, napi_callback_info) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_engine) return str(env, "");
  Result<Config> config = default_config();
  if (!config) return str(env, "默认参数有误：" + config.error());
  g_engine = std::make_shared<Engine>(config.value());
  g_interaction = std::make_shared<Interaction>(config.value());
  return str(env, "");
}

napi_value StartImu(napi_env env, napi_callback_info) {
  harmony_rotation().reset("imu_start");
  const Status started = g_recording->start_imu(g_imu, [](const ImuSample& sample) { harmony_rotation().push(sample); });
  return str(env, started.message);
}

napi_value StopImu(napi_env env, napi_callback_info) {
  g_recording->stop_imu(g_imu);
  harmony_rotation().reset("imu_stop");
  if (g_engine) g_recording->reset_imu_grid(*g_engine);
  return undefined(env);
}

napi_value PushImuNotify(napi_env env, napi_callback_info info) {
  const int64_t received_ns = monotonic_time_ns();
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
  const uint8_t* data = nullptr;
  size_t size = 0;
  if (!get_bytes(env, argv[0], &data, &size)) {
    napi_throw_type_error(env, nullptr, "需要 IMU 通知原始字节");
    return nullptr;
  }
  g_recording->imu_notify(g_imu, data, size, received_ns);
  return undefined(env);
}

napi_value LatestImu(napi_env env, napi_callback_info) {
  return str(env, g_recording->latest_imu(g_imu));
}

// protocolInfo(): { vendorId, productId, isoEndpoint, controlTimeoutMs, libusbAvailable }
napi_value ProtocolInfo(napi_env env, napi_callback_info) {
  napi_value o;
  napi_create_object(env, &o);
  set(env, o, "vendorId", num(env, cs30::kVendorId));
  set(env, o, "productId", num(env, cs30::kProductId));
  set(env, o, "isoEndpoint", num(env, cs30::kIsoEndpoint));
  set(env, o, "controlTimeoutMs", num(env, cs30::kControlTimeoutMs));
#ifdef LINGTOUCH_HARMONY_LIBUSB
  set(env, o, "libusbAvailable", boolean(env, true));
#else
  set(env, o, "libusbAvailable", boolean(env, false));
#endif
  return o;
}

napi_value StartupStepCount(napi_env env, napi_callback_info) {
  return num(env, static_cast<double>(Engine::startup_step_count()));
}

// startupStep(i): 启动表第 i 步（来自 perception/cs30/startup_sequence.json）
napi_value StartupStep(napi_env env, napi_callback_info info) {
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
  double di = 0;
  if (!get_double(env, argv[0], &di) || di < 0 || di >= static_cast<double>(Engine::startup_step_count())) {
    napi_throw_range_error(env, nullptr, "步骤号越界");
    return nullptr;
  }
  const cs30::Step& s = Engine::startup_step(static_cast<size_t>(di));
  napi_value o;
  napi_create_object(env, &o);
  const char* kind = s.kind == cs30::StepKind::kControl ? "control" : s.kind == cs30::StepKind::kSetAlt ? "alt" : "queue_iso";
  set(env, o, "kind", str(env, kind));
  set(env, o, "isIn", boolean(env, s.is_in()));
  set(env, o, "requestType", num(env, s.request_type));
  set(env, o, "request", num(env, s.request));
  set(env, o, "value", num(env, s.value));
  set(env, o, "index", num(env, s.index));
  set(env, o, "length", num(env, s.length));
  napi_value data;
  void* p = nullptr;
  napi_create_arraybuffer(env, s.data_length, &p, &data);
  if (s.data_length) std::memcpy(p, s.data, s.data_length);
  set(env, o, "data", data);
  set(env, o, "interfaceNumber", num(env, s.interface_number));
  set(env, o, "altSetting", num(env, s.alt_setting));
  set(env, o, "isoTransfers", num(env, s.iso_transfers));
  set(env, o, "isoTransferBytes", num(env, s.iso_transfer_bytes));
  set(env, o, "isoPackets", num(env, s.iso_packets));
  set(env, o, "isoTimeoutMs", num(env, s.iso_timeout_ms));
  set(env, o, "settleMs", num(env, s.settle_ms));
  return o;
}

// onStartupResponse(i, data): string —— IN 请求的设备返回值；空串表示成功
napi_value OnStartupResponse(napi_env env, napi_callback_info info) {
  napi_value argv[2];
  if (!get_args(env, info, 2, argv)) return nullptr;
  Engine* e = engine(env);
  if (!e) return nullptr;
  double di = 0;
  const uint8_t* data = nullptr;
  size_t size = 0;
  if (!get_double(env, argv[0], &di) || di < 0 || !get_bytes(env, argv[1], &data, &size))
    return str(env, "参数不对");
  Status s = e->on_startup_response(static_cast<size_t>(di), data, size);
  return str(env, s ? "" : s.message);
}

napi_value FinishStartup(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  if (!e) return nullptr;
  Status s = e->finish_startup();
  return str(env, s ? "" : s.message);
}

napi_value ResetStream(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  if (!e) return nullptr;
  e->reset_stream();
  if(g_interaction)g_interaction->invalidate();
  return undefined(env);
}

// pushIsoTransfer(buffer, descs): 一个等时传输的全部微帧。
// descs 是 Int32Array，每 3 个数一组 [申请长度, 实际长度, 状态]，第 i 个包从前面各包申请长度之和处开始。
napi_value PushIsoTransfer(napi_env env, napi_callback_info info) {
  napi_value argv[2];
  if (!get_args(env, info, 2, argv)) return nullptr;
  Engine* e = engine(env);
  if (!e) return nullptr;
  const uint8_t* buffer = nullptr;
  size_t buffer_size = 0;
  const uint8_t* desc_bytes = nullptr;
  size_t desc_size = 0;
  if (!get_bytes(env, argv[0], &buffer, &buffer_size) || !get_bytes(env, argv[1], &desc_bytes, &desc_size)) {
    napi_throw_type_error(env, nullptr, "pushIsoTransfer(ArrayBuffer, Int32Array)");
    return nullptr;
  }
  const size_t count = desc_size / (3 * sizeof(int32_t));
  std::vector<IsoPacketDesc> descs(count);
  for (size_t k = 0; k < count; ++k) {
    int32_t t[3];
    std::memcpy(t, desc_bytes + k * sizeof(t), sizeof(t));
    descs[k] = IsoPacketDesc{static_cast<uint32_t>(t[0] < 0 ? 0 : t[0]), static_cast<uint32_t>(t[1] < 0 ? 0 : t[1]), t[2]};
  }
  e->push_iso_transfer(buffer, buffer_size, descs.data(), descs.size());
  return undefined(env);
}

napi_value GridJson(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  if (!e) return nullptr;
  HeightGrid height;
  const OccupancyGrid travel = e->latest_grid(&height);
  std::string json = grid_json(travel, monotonic_now_ns());
  json.pop_back();
  json += ",\"height_status\":\"" + std::string(grid_status_name(height.status)) + "\"";
  json += ",\"height_max_forward_m\":" + std::to_string(e->config().height_view.max_forward_m);
  json += ",\"height_cells\":\"";
  for (CellState cell : height.cells) json += static_cast<char>('0' + static_cast<int>(cell));
  json += "\"}";
  return str(env, json);
}

napi_value StatsJson(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  return e ? str(env, stats_json(e->stats())) : nullptr;
}

napi_value DeviceSummary(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  return e ? str(env, e->device_summary()) : nullptr;
}

napi_value ConfigText(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  return e ? str(env, format_config(e->config())) : nullptr;
}

// 0 = 配置里留空，1 = flat，2 = raised
napi_value ConfigUnknownPolicy(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  if (!e) return nullptr;
  const auto& p = e->config().tactile.unknown_cell_policy;
  return num(env, p ? static_cast<double>(*p) : 0);
}

// encodeLatest(policy): ArrayBuffer（15 字节）或 undefined（原因见 lastError()）
napi_value EncodeLatest(napi_env env, napi_callback_info info) {
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
  Engine* e = engine(env);
  if (!e) return nullptr;
  double policy = 0;
  get_double(env, argv[0], &policy);
  Result<LegacyFrame> f = e->encode_legacy(e->latest_grid(), static_cast<UnknownCellPolicy>(static_cast<int>(policy)));
  if (!f) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_last_error = f.error();
    return undefined(env);
  }
  napi_value out;
  void* p = nullptr;
  napi_create_arraybuffer(env, kLegacyFrameBytes, &p, &out);
  std::memcpy(p, f.value().data(), kLegacyFrameBytes);
  return out;
}

// encodeLatestPcb12(policy): ArrayBuffer（新板 10 字节）或 undefined（原因见 lastError()）。
// 出行图按 C4-AI 决赛版拼成一帧（主阵 = 出行图，信号位 = 缩略），同时凸起上限取自配置 tactile.max_raised_dots。
napi_value EncodeLatestPcb12(napi_env env, napi_callback_info info) {
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
  Engine* e = engine(env);
  if (!e) return nullptr;
  double policy = 0;
  get_double(env, argv[0], &policy);
  if(!std::isfinite(policy) || (policy!=1 && policy!=2)) {
    std::lock_guard<std::mutex> lock(g_mutex);g_last_error="未知格表示必须选择平或凸";return undefined(env);
  }
  g_interaction->update(e->latest_grid());
  Result<Pcb12Encoded> f = g_interaction->encode(static_cast<UnknownCellPolicy>(static_cast<int>(policy)));
  if (!f) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_last_error = f.error();
    return undefined(env);
  }
  napi_value out;
  void* p = nullptr;
  napi_create_arraybuffer(env, kPcb12Modules, &p, &out);
  std::memcpy(p, f.value().bytes.data(), kPcb12Modules);
  return out;
}

napi_value LastError(napi_env env, napi_callback_info) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return str(env, g_last_error);
}

napi_value PlaneCheck(napi_env env, napi_callback_info) {
  if (g_recording->active()) return str(env, "录制中，算法暂停");
  Engine* e = engine(env);
  if (!e) return nullptr;
  DepthFrame frame;
  if (!e->latest_frame(&frame)) return str(env, "还没有收到帧");
  const std::optional<CameraIntrinsics> in = e->intrinsics();
  if (!in) return str(env, "没有可用内参");
  return str(env, format_plane_check(check_planarity(frame, *in, e->config().depth, 0.5)));
}

bool get_string(napi_env env, napi_value v, std::string* out) {
  size_t len = 0;
  if (napi_get_value_string_utf8(env, v, nullptr, 0, &len) != napi_ok) return false;
  std::string s(len, '\0');
  if (napi_get_value_string_utf8(env, v, &s[0], len + 1, &len) != napi_ok) return false;
  s.resize(len);
  *out = s;
  return true;
}

napi_value ConfigureRotation(napi_env env, napi_callback_info info) {
  napi_value args[1];
  if (!get_args(env, info, 1, args)) return nullptr;
  std::string config;
  if (!get_string(env, args[0], &config)) return str(env, "无效配置文本");
  return str(env, harmony_rotation().configure_text(config).message);
}
napi_value ConfigureImuDepth(napi_env env, napi_callback_info info) {
  napi_value args[2];
  Engine* e = engine(env);
  if (!e || !get_args(env, info, 2, args)) return nullptr;
  std::string axes;
  double height;
  if (!get_string(env, args[0], &axes) || !get_double(env, args[1], &height))
    return str(env, "安装方向或高度无效");
  const auto result = g_recording->configure_imu_depth(*e, harmony_rotation(), axes, height);
  if (result) g_interaction->invalidate();
  return str(env, result.message);
}
napi_value ReferenceRotation(napi_env env, napi_callback_info) {
  const auto result = harmony_rotation().level_reference(monotonic_time_ns());
  if (result && g_engine) g_recording->reset_imu_grid(*g_engine);
  return str(env, result.message);
}
napi_value StartRotationLog(napi_env env, napi_callback_info info) {
  napi_value args[1];
  if (!get_args(env, info, 1, args)) return nullptr;
  std::string path;
  if (!get_string(env, args[0], &path)) return str(env, "无效日志路径");
  const auto result = harmony_rotation().start_log(path);
  if (result && g_engine) g_recording->reset_imu_grid(*g_engine);
  return str(env, result.message);
}
napi_value StopRotationLog(napi_env env, napi_callback_info) {
  return str(env, harmony_rotation().stop_log().message);
}

// saveLatestFrame(path): string —— 真机验收第 1 条；空串表示成功
napi_value SaveLatestFrame(napi_env env, napi_callback_info info) {
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
  Engine* e = engine(env);
  if (!e) return nullptr;
  std::string path;
  if (!get_string(env, argv[0], &path)) return str(env, "参数不对");
  Status s = e->save_latest_frame(path);
  return str(env, s ? "" : s.message);
}

// processFrameFile(path): string —— 栅格 JSON（含 digest）；失败时 {"error": …}。真机验收第 3 条
napi_value ProcessFrameFile(napi_env env, napi_callback_info info) {
  if (g_recording->active()) return str(env, "{\"error\":\"录制中，算法暂停\"}");
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
  Engine* e = engine(env);
  if (!e) return nullptr;
  std::string path;
  if (!get_string(env, argv[0], &path)) return str(env, "{\"error\":\"参数不对\"}");
  Result<OccupancyGrid> g = e->process_frame_file(path);
  if (!g) return str(env, "{\"error\":\"" + json_escape(g.error()) + "\"}");
  return str(env, grid_json(g.value(), g.value().capture_time_ns));
}

// ---- 备选路径：getFileDescriptor + libusb_wrap_sys_device ----

// openFd(fd): string —— 空串表示已开流
napi_value OpenFd(napi_env env, napi_callback_info info) {
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
#ifdef LINGTOUCH_HARMONY_LIBUSB
  Engine* e = engine(env);
  if (!e) return nullptr;
  double fd = -1;
  get_double(env, argv[0], &fd);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_libusb.reset();
  g_libusb_log.clear();
  auto source = Cs30LibusbSource::open_fd(static_cast<int>(fd), e, [](const std::string& m) { g_libusb_log.push_back(m); });
  if (!source) return str(env, source.error());
  Status s = source.value()->start();
  if (!s) return str(env, s.message);
  g_libusb = std::move(source.value());
  return str(env, "");
#else
  (void)argv;
  return str(env, "这次编译没有包含 libusb（LINGTOUCH_HARMONY_LIBUSB=OFF）");
#endif
}

napi_value CloseFd(napi_env env, napi_callback_info) {
#ifdef LINGTOUCH_HARMONY_LIBUSB
  std::lock_guard<std::mutex> lock(g_mutex);
  g_libusb.reset();
#endif
  return undefined(env);
}

napi_value LibusbLog(napi_env env, napi_callback_info) {
  std::string all;
#ifdef LINGTOUCH_HARMONY_LIBUSB
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const std::string& line : g_libusb_log) all += line + "\n";
#endif
  return str(env, all);
}

}  // namespace

#if defined(LINGTOUCH_HARMONY_EDGE) || defined(EDGE_HOST_TEST)
void register_edge_stream(napi_env,napi_value);
napi_value EdgeRun(napi_env, napi_callback_info);
#endif
EXTERN_C_START
static napi_value RegisterExports(napi_env env, napi_value exports) {
  napi_property_descriptor desc[] = {
#if defined(LINGTOUCH_HARMONY_EDGE) || defined(EDGE_HOST_TEST)
      {"edgeRun", nullptr, EdgeRun, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"findProcess", nullptr, FindProcess, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"findSingle", nullptr, FindSingle, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"readText", nullptr, ReadText, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"trialPin", nullptr, TrialPin, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"trialRange", nullptr, TrialRange, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"findTake", nullptr, FindTake, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"findReset", nullptr, FindReset, nullptr, nullptr, nullptr, napi_default, nullptr},
#endif
      {"init", nullptr, Init, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"configureImuDepth", nullptr, ConfigureImuDepth, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"configureRotation", nullptr, ConfigureRotation, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"referenceRotation", nullptr, ReferenceRotation, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"startRotationLog", nullptr, StartRotationLog, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"stopRotationLog", nullptr, StopRotationLog, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"startImu", nullptr, StartImu, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"stopImu", nullptr, StopImu, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"pushImuNotify", nullptr, PushImuNotify, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"latestImu", nullptr, LatestImu, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"protocolInfo", nullptr, ProtocolInfo, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"startupStepCount", nullptr, StartupStepCount, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"startupStep", nullptr, StartupStep, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"onStartupResponse", nullptr, OnStartupResponse, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"finishStartup", nullptr, FinishStartup, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"resetStream", nullptr, ResetStream, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"pushIsoTransfer", nullptr, PushIsoTransfer, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"gridJson", nullptr, GridJson, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"statsJson", nullptr, StatsJson, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"deviceSummary", nullptr, DeviceSummary, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"configText", nullptr, ConfigText, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"configUnknownPolicy", nullptr, ConfigUnknownPolicy, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"encodeLatest", nullptr, EncodeLatest, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"encodeLatestPcb12", nullptr, EncodeLatestPcb12, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"lastError", nullptr, LastError, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"planeCheck", nullptr, PlaneCheck, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"saveLatestFrame", nullptr, SaveLatestFrame, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"processFrameFile", nullptr, ProcessFrameFile, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"openFd", nullptr, OpenFd, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"closeFd", nullptr, CloseFd, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"libusbLog", nullptr, LibusbLog, nullptr, nullptr, nullptr, napi_default, nullptr},
  };
  napi_define_properties(env, exports, sizeof(desc) / sizeof(desc[0]), desc);
#if defined(LINGTOUCH_HARMONY_EDGE) || defined(EDGE_HOST_TEST)
  register_edge_stream(env,exports);
#endif
  register_camera_api(env,exports,[]{std::lock_guard<std::mutex> lock(g_mutex);return g_engine;},
    []{std::shared_ptr<Interaction> interaction;
      {std::lock_guard<std::mutex> lock(g_mutex);interaction=g_interaction;}
      if(interaction)interaction->invalidate();},
    [](Engine& engine,const FrameBundle& frame){return g_recording->frame(engine,frame,&harmony_rotation());});
  register_recording_api(env,exports,
    []{std::lock_guard<std::mutex> lock(g_mutex);return g_engine;},g_recording,&g_imu,
    []{std::shared_ptr<Interaction> interaction;
      {std::lock_guard<std::mutex> lock(g_mutex);interaction=g_interaction;}
      if(interaction)interaction->invalidate();});
  register_interaction_api(env,exports,
    []{std::lock_guard<std::mutex> lock(g_mutex);return g_interaction;},
    []{std::lock_guard<std::mutex> lock(g_mutex);return g_engine;});
  return exports;
}
EXTERN_C_END

#ifdef NODE_API_MODULE_GET_API_VERSION
// Node host tests must register separately for every Worker environment.
NAPI_MODULE(entry, RegisterExports)
#else
static napi_module g_module = {1, 0, nullptr, RegisterExports, "entry", nullptr, {nullptr}};

extern "C" __attribute__((constructor)) void RegisterEntryModule(void) { napi_module_register(&g_module); }
#endif
