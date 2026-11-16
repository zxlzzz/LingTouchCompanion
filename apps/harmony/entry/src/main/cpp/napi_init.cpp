// ArkTS（import core from 'libentry.so'）↔ 核心。只做转换，不放业务逻辑。
//
// 主路径：ArkTS 用 usbManager 执行启动表、用 usbSubmitTransfer 收等时包，每个传输回调
// 调一次 pushIsoTransfer（按批：一次 32 个微帧），不是每包一次跨层调用。
// 备选路径（真机清单里和主路径一起测）：usbManager.getFileDescriptor 拿 fd，交给 openFd，
// 由 native 的 libusb_wrap_sys_device 走和安卓相同的流程。
#include "napi/native_api.h"

#include <cstdint>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../../../../../common/imu_input.h"
#include "lingtouch/config.h"
#include "lingtouch/engine.h"
#include "lingtouch/perception/cs30_protocol.h"
#include "lingtouch/perception/pipeline.h"
#include "lingtouch/report_json.h"
#include "travel/travel_depth.h"
#ifdef LINGTOUCH_HARMONY_LIBUSB
#include "lingtouch/perception/cs30_libusb_source.h"
#endif

using namespace lingtouch;

namespace {

std::mutex g_mutex;
std::unique_ptr<Engine> g_engine;
ImuInput g_imu;
std::string g_last_error;
uint64_t g_last_color_id = 0;  // latestColorJpeg 上次交出去的帧号
ColorPair g_find_pair;
std::optional<harmony_travel::Calibration> g_travel_calibration;
std::vector<harmony_travel::Sample> g_travel_recent;
#ifdef LINGTOUCH_HARMONY_LIBUSB
std::mutex g_libusb_mutex;
std::mutex g_libusb_log_mutex;
std::vector<std::string> g_libusb_log;
std::unique_ptr<Cs30LibusbSource> g_libusb;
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

// ArrayBuffer 或 TypedArray（Uint8Array 等）→ 指针和字节数，不拷贝
bool get_bytes(napi_env env, napi_value v, const uint8_t** data, size_t* size) {
  bool is_ab = false;
  napi_is_arraybuffer(env, v, &is_ab);
  if (is_ab) {
    void* p = nullptr;
    if (napi_get_arraybuffer_info(env, v, &p, size) != napi_ok) return false;
    *data = static_cast<const uint8_t*>(p);
    return true;
  }
  bool is_ta = false;
  napi_is_typedarray(env, v, &is_ta);
  if (!is_ta) return false;
  napi_typedarray_type type;
  size_t length = 0, offset = 0;
  void* p = nullptr;
  napi_value ab;
  if (napi_get_typedarray_info(env, v, &type, &length, &p, &ab, &offset) != napi_ok) return false;
  size_t element = 1;
  if (type == napi_int16_array || type == napi_uint16_array) element = 2;
  if (type == napi_int32_array || type == napi_uint32_array || type == napi_float32_array) element = 4;
  if (type == napi_float64_array) element = 8;
  *data = static_cast<const uint8_t*>(p);
  *size = length * element;
  return true;
}

bool get_string(napi_env env, napi_value v, std::string* out);

Engine* engine(napi_env env) {
  if (!g_engine) napi_throw_error(env, nullptr, "核心还没初始化，先调用 init()");
  return g_engine.get();
}

// init(findOnly?): string —— 空串表示成功
napi_value Init(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[1];
  bool find_only = false;
  if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok ||
      (argc > 0 && napi_get_value_bool(env, argv[0], &find_only) != napi_ok)) {
    return str(env, "init 的 findOnly 参数应为布尔值");
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_engine) return str(env, "");
  Result<Config> config = default_config();
  if (!config) return str(env, "默认参数有误：" + config.error());
  g_engine = std::make_unique<Engine>(config.value(), !find_only);
  return str(env, "");
}

napi_value StartImu(napi_env env, napi_callback_info) {
  const Status started = g_imu.start();
  return str(env, started.message);
}

napi_value StopImu(napi_env env, napi_callback_info) {
  g_imu.stop();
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
  g_imu.push(data, size, received_ns);
  return undefined(env);
}

napi_value LatestImu(napi_env env, napi_callback_info) {
  return str(env, g_imu.latest_text());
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
  Engine* e = engine(env);
  if (!e) return nullptr;
  const cs30::Step& s = e->active_startup_step(static_cast<size_t>(di));  // 开了彩色时 0xa100 那步的数据不同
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
  Status s = e->finish_startup(e->color_enabled());
  if (s) {
    const auto intrinsics = e->intrinsics();
    if (intrinsics) {
      const auto& in = *intrinsics;
      g_travel_calibration = harmony_travel::Calibration{
          in.width, in.height, in.fx, in.fy, in.cx, in.cy, in.k1, in.k2, in.p1, in.p2, in.k3, in.id};
    }
  }
  return str(env, s ? "" : s.message);
}

napi_value ResetStream(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  if (!e) return nullptr;
  e->reset_stream();
  g_find_pair = ColorPair{};
  g_travel_calibration.reset();
  g_travel_recent.clear();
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

// setColorEnabled(on): 下次开流是否同时开彩色（寻物用）。开流中改不生效，要断开相机重连。
napi_value SetColorEnabled(napi_env env, napi_callback_info info) {
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
  Engine* e = engine(env);
  if (!e) return nullptr;
  bool on = false;
  napi_get_value_bool(env, argv[0], &on);
  e->set_color_enabled(on);
  return undefined(env);
}

// latestColorJpeg(): ArrayBuffer | undefined —— 比上次交出去的更新的一张 640×480 JPEG；没有新的返回 undefined
napi_value LatestColorJpeg(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  if (!e) return nullptr;
  ColorPair pair;
  if (!e->latest_color(&pair, g_last_color_id)) return undefined(env);
  g_last_color_id = pair.frame_id;
  napi_value out;
  void* p = nullptr;
  napi_create_arraybuffer(env, pair.jpeg.size(), &p, &out);
  std::memcpy(p, pair.jpeg.data(), pair.jpeg.size());
  return out;
}

// Preview-only polls leave the exposure used by locateFind pinned during inference.
napi_value LatestFindPair(napi_env env, napi_callback_info info) {
  Engine* e = engine(env);
  if (!e) return nullptr;
  napi_value argv[2];
  size_t argc = 2;
  double after = 0;
  bool preview_only = false;
  if (napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr) != napi_ok || argc == 0 ||
      !get_double(env, argv[0], &after) ||
      (argc > 1 && napi_get_value_bool(env, argv[1], &preview_only) != napi_ok)) return undefined(env);
  ColorPair preview;
  ColorPair& pair = preview_only ? preview : g_find_pair;
  if (!e->latest_color(&pair, static_cast<uint64_t>(after))) return undefined(env);
  napi_value result, jpeg;
  void* data = nullptr;
  napi_create_object(env, &result);
  napi_create_arraybuffer(env, pair.jpeg.size(), &data, &jpeg);
  std::memcpy(data, pair.jpeg.data(), pair.jpeg.size());
  set(env, result, "id", num(env, static_cast<double>(pair.frame_id)));
  set(env, result, "jpeg", jpeg);
  const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  set(env, result, "ageMs", num(env, (now - pair.capture_time_ns) / 1000000.0));
  return result;
}
struct TravelWork {
  harmony_travel::Calibration calibration;
  harmony_travel::Sample current;
  std::vector<harmony_travel::Sample> recent;
  harmony_travel::Result result;
  napi_deferred deferred = nullptr;
  napi_async_work work = nullptr;
};

napi_value TravelResultValue(napi_env env, const harmony_travel::Result& result) {
  napi_value value;
  napi_create_object(env, &value);
  set(env, value, "cells", str(env, result.cells));
  set(env, value, "error", str(env, result.error));
  return value;
}

napi_value ResetTravelHistory(napi_env env, napi_callback_info) {
  g_travel_recent.clear();
  return undefined(env);
}

// Selected frames run on a worker with the two preceding samples from the
// same USB RGB-D stream that ArkTS uses for preview and find.
napi_value TravelDepth(napi_env env, napi_callback_info info) {
  napi_value argv[2];
  if (!get_args(env, info, 2, argv)) return nullptr;
  double id = 0;
  bool process = false;
  if (!get_double(env, argv[0], &id) || napi_get_value_bool(env, argv[1], &process) != napi_ok ||
      id != static_cast<double>(g_find_pair.frame_id) || g_find_pair.depth_mm.empty()) {
    return undefined(env);
  }

  const int64_t time = g_find_pair.capture_time_ns;
  std::unique_ptr<TravelWork> work;
  if (process) {
    work = std::make_unique<TravelWork>();
    work->current = {g_find_pair.frame_id, time, g_find_pair.depth_mm};
    work->recent = g_travel_recent;
    if (g_travel_calibration) work->calibration = *g_travel_calibration;
  }
  constexpr int64_t kSampleIntervalNs = 160000000;
  if (g_travel_recent.empty() || time - g_travel_recent.back().time_ns >= kSampleIntervalNs) {
    if (g_travel_recent.size() == 2) g_travel_recent.erase(g_travel_recent.begin());
    g_travel_recent.push_back({g_find_pair.frame_id, time, g_find_pair.depth_mm});
  }
  if (!work) return undefined(env);

  napi_value promise;
  if (napi_create_promise(env, &work->deferred, &promise) != napi_ok) {
    napi_throw_error(env, nullptr, "无法创建出行计算任务");
    return nullptr;
  }
  if (work->calibration.id.empty()) {
    napi_resolve_deferred(env, work->deferred, TravelResultValue(env, {{}, "相机标定不可用，请重连相机"}));
    return promise;
  }
  const napi_status created = napi_create_async_work(env, nullptr, str(env, "travelDepth"),
      [](napi_env, void* data) {
        auto& task = *static_cast<TravelWork*>(data);
        try {
          task.result = harmony_travel::Process(task.calibration, std::move(task.current), std::move(task.recent));
        } catch (...) {
          task.result.error = "出行点阵计算失败";
        }
      },
      [](napi_env env, napi_status status, void* data) {
        std::unique_ptr<TravelWork> task(static_cast<TravelWork*>(data));
        if (status != napi_ok) task->result.error = "出行点阵计算未完成";
        napi_resolve_deferred(env, task->deferred, TravelResultValue(env, task->result));
        napi_delete_async_work(env, task->work);
      }, work.get(), &work->work);
  if (created != napi_ok || napi_queue_async_work(env, work->work) != napi_ok) {
    if (created == napi_ok) napi_delete_async_work(env, work->work);
    napi_resolve_deferred(env, work->deferred, TravelResultValue(env, {{}, "出行计算任务启动失败"}));
    return promise;
  }
  work.release();
  return promise;
}

napi_value LocateFind(napi_env env,napi_callback_info info){
 Engine* e=engine(env);if(!e)return nullptr;napi_value argv[12];
 if(!get_args(env,info,12,argv))return nullptr;
 double id=0,x0=0,y0=0,x1=0,y1=0,cell=.05;bool fine=false,contact=false,temporal=false,reset=false;double category=-1;const uint8_t*rgba=nullptr;size_t bytes=0;
 if(!get_double(env,argv[0],&id)||!get_double(env,argv[1],&x0)||!get_double(env,argv[2],&y0)||
 !get_double(env,argv[3],&x1)||!get_double(env,argv[4],&y1)||!get_bytes(env,argv[5],&rgba,&bytes)||
 !get_double(env,argv[6],&cell)||napi_get_value_bool(env,argv[7],&fine)!=napi_ok||napi_get_value_bool(env,argv[8],&contact)!=napi_ok||
 !get_double(env,argv[9],&category)||napi_get_value_bool(env,argv[10],&temporal)!=napi_ok||napi_get_value_bool(env,argv[11],&reset)!=napi_ok||
 id!=static_cast<double>(g_find_pair.frame_id))return str(env,"{\"ok\":false,\"reason\":\"图像帧已失效\"}");
 return str(env,find_json(e->locate_find(g_find_pair,rgba,bytes,FindBox{x0,y0,x1,y1},cell,fine,contact,static_cast<int>(category),temporal,reset)));
}

// saveColorPair(prefix): string —— 把最近一对同帧的彩色和深度存成 prefix.jpg 和 prefix.depth.raw（640×480 uint16 小端毫米）
napi_value SaveColorPair(napi_env env, napi_callback_info info) {
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
  Engine* e = engine(env);
  if (!e) return nullptr;
  std::string prefix;
  if (!get_string(env, argv[0], &prefix)) return str(env, "参数不对");
  ColorPair pair;
  if (!e->latest_color(&pair, 0)) return str(env, "还没有彩色帧");
  FILE* f = std::fopen((prefix + ".jpg").c_str(), "wb");
  if (!f) return str(env, "打不开文件：" + prefix + ".jpg");
  std::fwrite(pair.jpeg.data(), 1, pair.jpeg.size(), f);
  std::fclose(f);
  f = std::fopen((prefix + ".depth.raw").c_str(), "wb");
  if (!f) return str(env, "打不开文件：" + prefix + ".depth.raw");
  std::fwrite(pair.depth_mm.data(), sizeof(uint16_t), pair.depth_mm.size(), f);  // 鸿蒙和安卓都是小端
  std::fclose(f);
  return str(env, "");
}

napi_value GridJson(napi_env env, napi_callback_info) {
  Engine* e = engine(env);
  return e ? str(env, grid_json(e->latest_grid(), monotonic_now_ns())) : nullptr;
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

// 0 = 配置里没设定（待 Hsinlung 定），1 = flat，2 = raised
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

napi_value LastError(napi_env env, napi_callback_info) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return str(env, g_last_error);
}

napi_value PlaneCheck(napi_env env, napi_callback_info) {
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

struct FdWork {
  napi_async_work work = nullptr;
  napi_deferred deferred = nullptr;
  Engine* engine = nullptr;
  int fd = -1;
  bool opening = false;
  std::string error;
};

void RunFdWork(napi_env, void* data) {
  auto& task = *static_cast<FdWork*>(data);
#ifdef LINGTOUCH_HARMONY_LIBUSB
  try {
    std::lock_guard<std::mutex> lock(g_libusb_mutex);
    if (g_libusb) {
      const auto stopped = g_libusb->stop();
      if (!stopped) { task.error = stopped.message; return; }
      g_libusb.reset();
    }
    if (!task.opening) return;
    {
      std::lock_guard<std::mutex> log_lock(g_libusb_log_mutex);
      g_libusb_log.clear();
    }
    auto source = Cs30LibusbSource::open_fd(task.fd, task.engine, [](const std::string& line) {
      std::lock_guard<std::mutex> log_lock(g_libusb_log_mutex);
      if (g_libusb_log.size() >= 64) g_libusb_log.erase(g_libusb_log.begin());
      g_libusb_log.push_back(line);
    });
    if (!source) { task.error = source.error(); return; }
    g_libusb = std::move(source.value());
    task.error = g_libusb->start().message;
  } catch (...) { task.error = "原生 USB 操作异常"; }
#else
  if (task.opening) task.error = "这次编译没有包含 libusb";
#endif
}

napi_value QueueFdWork(napi_env env, std::unique_ptr<FdWork> task) {
  napi_value promise;
  if (napi_create_promise(env, &task->deferred, &promise) != napi_ok) return nullptr;
  if (napi_create_async_work(env, nullptr, str(env, "cs30UsbFd"), RunFdWork,
      [](napi_env callback_env, napi_status status, void* data) {
        std::unique_ptr<FdWork> finished(static_cast<FdWork*>(data));
        if (status != napi_ok) finished->error = "原生 USB 任务被取消";
        napi_resolve_deferred(callback_env, finished->deferred, str(callback_env, finished->error));
        napi_delete_async_work(callback_env, finished->work);
      }, task.get(), &task->work) != napi_ok || napi_queue_async_work(env, task->work) != napi_ok) {
    if (task->work) napi_delete_async_work(env, task->work);
    napi_resolve_deferred(env, task->deferred, str(env, "无法提交原生 USB 任务"));
    return promise;
  }
  task.release();
  return promise;
}

napi_value OpenFd(napi_env env, napi_callback_info info) {
  napi_value argv[1];
  if (!get_args(env, info, 1, argv)) return nullptr;
  double fd = -1;
  if (!get_double(env, argv[0], &fd) || fd < 0 || fd >= 88000000) {
    napi_throw_range_error(env, nullptr, "USB 文件描述符无效");
    return nullptr;
  }
  auto task = std::make_unique<FdWork>();
  task->engine = engine(env);
  if (!task->engine) return nullptr;
  task->fd = static_cast<int>(fd);
  task->opening = true;
  return QueueFdWork(env, std::move(task));
}

napi_value CloseFd(napi_env env, napi_callback_info) {
  return QueueFdWork(env, std::make_unique<FdWork>());
}

napi_value FdTransportIssue(napi_env env, napi_callback_info) {
#ifdef LINGTOUCH_HARMONY_LIBUSB
  std::unique_lock<std::mutex> lock(g_libusb_mutex, std::try_to_lock);
  if (lock && g_libusb && !g_libusb->streaming()) {
    return str(env, g_libusb->last_transfer_status() == 5 ? "CS30 已断开" : "libusb 等时传输已停止");
  }
#endif
  return str(env, "");
}

napi_value LibusbLog(napi_env env, napi_callback_info) {
  std::string all;
#ifdef LINGTOUCH_HARMONY_LIBUSB
  std::lock_guard<std::mutex> lock(g_libusb_log_mutex);
  for (const std::string& line : g_libusb_log) all += line + "\n";
#endif
  return str(env, all);
}

}  // namespace

EXTERN_C_START
static napi_value RegisterExports(napi_env env, napi_value exports) {
  napi_property_descriptor desc[] = {
      {"init", nullptr, Init, nullptr, nullptr, nullptr, napi_default, nullptr},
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
      {"setColorEnabled", nullptr, SetColorEnabled, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"latestColorJpeg", nullptr, LatestColorJpeg, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"latestFindPair", nullptr, LatestFindPair, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"travelDepth", nullptr, TravelDepth, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"resetTravelHistory", nullptr, ResetTravelHistory, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"locateFind", nullptr, LocateFind, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"saveColorPair", nullptr, SaveColorPair, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"gridJson", nullptr, GridJson, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"statsJson", nullptr, StatsJson, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"deviceSummary", nullptr, DeviceSummary, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"configText", nullptr, ConfigText, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"configUnknownPolicy", nullptr, ConfigUnknownPolicy, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"encodeLatest", nullptr, EncodeLatest, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"lastError", nullptr, LastError, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"planeCheck", nullptr, PlaneCheck, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"saveLatestFrame", nullptr, SaveLatestFrame, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"processFrameFile", nullptr, ProcessFrameFile, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"openFd", nullptr, OpenFd, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"closeFd", nullptr, CloseFd, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"fdTransportIssue", nullptr, FdTransportIssue, nullptr, nullptr, nullptr, napi_default, nullptr},
      {"libusbLog", nullptr, LibusbLog, nullptr, nullptr, nullptr, napi_default, nullptr},
  };
  napi_define_properties(env, exports, sizeof(desc) / sizeof(desc[0]), desc);
  return exports;
}
EXTERN_C_END

static napi_module g_module = {1, 0, nullptr, RegisterExports, "entry", nullptr, {nullptr}};

extern "C" __attribute__((constructor)) void RegisterEntryModule(void) { napi_module_register(&g_module); }
