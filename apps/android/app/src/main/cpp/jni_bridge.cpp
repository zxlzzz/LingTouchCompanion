// Kotlin（com.lingtouch.companion.NativeCore）↔ 核心。只做转换，不放业务逻辑。
#include <jni.h>

#include <cstdio>
#include <chrono>
#include <ctime>
#include <sstream>
#include <iomanip>
#include <deque>
#include <memory>
#include <mutex>
#include <string>

#ifdef __ANDROID__
#include <android/log.h>
#endif

#include "../../../../../common/imu_input.h"
#include "lingtouch/config.h"
#include "lingtouch/engine.h"
#include "lingtouch/perception/cs30_libusb_source.h"
#include "lingtouch/perception/pipeline.h"
#include "lingtouch/report_json.h"

using namespace lingtouch;

namespace {

// 最近的取流日志，界面直接显示，排查不依赖 adb
std::mutex g_log_mutex;
std::deque<std::string> g_log;
std::string g_log_path;

void log_line(const std::string& message) {
  {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    if (!g_log_path.empty()) {
      const auto now = std::chrono::system_clock::now();
      const auto time = std::chrono::system_clock::to_time_t(now);
      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
      char stamp[64] = {}; std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", std::localtime(&time));
      std::ostringstream line; std::istringstream input(message); std::string part;
      while (std::getline(input, part)) line << stamp << '.' << std::setw(3) << std::setfill('0') << ms << " [LingTouchCore] " << part << '\n';
      const auto bytes = line.str();
      if (FILE* file = std::fopen(g_log_path.c_str(), "ab")) { std::fwrite(bytes.data(), 1, bytes.size(), file); std::fclose(file); }
    }
    g_log.push_back(message);
    if (g_log.size() > 60) g_log.pop_front();
  }
#ifdef __ANDROID__
  __android_log_print(ANDROID_LOG_INFO, "LingTouchCore", "%s", message.c_str());
#else
  std::fprintf(stderr, "[LingTouchCore] %s\n", message.c_str());
#endif
}

struct NativeState {
  std::unique_ptr<Engine> engine;
  ImuInput imu;
  std::mutex camera_mutex;
  std::unique_ptr<Cs30LibusbSource> camera;
  ColorPair find_pair;
  std::mutex find_pair_mutex;
  std::mutex error_mutex;
  std::string last_error;

  void set_error(const std::string& e) {
    std::lock_guard<std::mutex> lock(error_mutex);
    last_error = e;
  }
};

NativeState* state(jlong handle) { return reinterpret_cast<NativeState*>(handle); }

jstring to_jstring(JNIEnv* env, const std::string& s) { return env->NewStringUTF(s.c_str()); }

std::string& create_error() {
  static std::string e;
  return e;
}

}  // namespace

extern "C" {

JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativeSetLogPath(JNIEnv* env, jclass, jstring path) {
  const char* text = env->GetStringUTFChars(path, nullptr);
  if (!text) return;
  { std::lock_guard<std::mutex> lock(g_log_mutex); g_log_path = text; }
  env->ReleaseStringUTFChars(path, text);
  log_line("native log file enabled");
}


JNIEXPORT jlong JNICALL Java_com_lingtouch_companion_NativeCore_nativeCreate(JNIEnv*, jclass) {
  Result<Config> config = default_config();
  if (!config) {
    create_error() = "默认参数有误：" + config.error();
    log_line(create_error());
    return 0;
  }
  auto* s = new NativeState();
  s->engine = std::make_unique<Engine>(config.value());
  return reinterpret_cast<jlong>(s);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeCreateError(JNIEnv* env, jclass) {
  return to_jstring(env, create_error());
}

JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativeDestroy(JNIEnv*, jclass, jlong handle) {
  NativeState* s = state(handle);
  if (s == nullptr) return;
  {
    std::lock_guard<std::mutex> lock(s->camera_mutex);
    s->camera.reset();
  }
  delete s;
}

JNIEXPORT jlong JNICALL Java_com_lingtouch_companion_NativeCore_nativeImuTimeNs(JNIEnv*, jclass) {
  return monotonic_time_ns();
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeStartImu(JNIEnv* env, jclass, jlong handle) {
  const Status started = state(handle)->imu.start();
  return started ? nullptr : to_jstring(env, started.message);
}

JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativeStopImu(JNIEnv*, jclass, jlong handle) {
  state(handle)->imu.stop();
}

JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativePushImuNotify(
    JNIEnv* env, jclass, jlong handle, jbyteArray bytes, jlong received_ns) {
  const jsize size = env->GetArrayLength(bytes);
  if (size == 0) return;
  jbyte* data = env->GetByteArrayElements(bytes, nullptr);
  if (data == nullptr) return;
  state(handle)->imu.push(reinterpret_cast<const uint8_t*>(data), static_cast<size_t>(size), received_ns);
  env->ReleaseByteArrayElements(bytes, data, JNI_ABORT);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeLatestImu(JNIEnv* env, jclass, jlong handle) {
  return to_jstring(env, state(handle)->imu.latest_text());
}

// 返回 null 表示成功，否则是错误说明。fd 来自 UsbDeviceConnection.getFileDescriptor()，由 Kotlin 侧关闭。
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeOpenCamera(JNIEnv* env, jclass, jlong handle,
                                                                                   jint fd) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->camera_mutex);
  s->camera.reset();
  { std::lock_guard<std::mutex> lock(g_log_mutex); g_log.clear(); }
  log_line("nativeOpenCamera fd=" + std::to_string(fd));
  Result<std::unique_ptr<Cs30LibusbSource>> source = Cs30LibusbSource::open_fd(fd, s->engine.get(), log_line, /*interfaces_preclaimed=*/true);
  if (!source) { log_line("open_fd failed: " + source.error()); return to_jstring(env, source.error()); }
  log_line("open_fd success; starting camera (one attempt, no automatic retry)");
  Status started = source.value()->start();
  if (!started) { log_line("start failed: " + started.message); return to_jstring(env, started.message); }
  log_line("start success");
  s->camera = std::move(source.value());
  return nullptr;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeUsbLog(JNIEnv* env, jclass) {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  std::string text;
  for (const std::string& line : g_log) text += line + "\n";
  return to_jstring(env, text);
}

JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativeCloseCamera(JNIEnv*, jclass, jlong handle) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->camera_mutex);
  s->camera.reset();  // 停流、release；fd 由 Kotlin 侧随后关闭
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeResetCamera(JNIEnv* env, jclass, jlong handle) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->camera_mutex);
  if (!s->camera) return to_jstring(env, "相机没有打开");
  Status r = s->camera->reset_device();
  return r ? nullptr : to_jstring(env, r.message);
}

JNIEXPORT jboolean JNICALL Java_com_lingtouch_companion_NativeCore_nativeCameraStreaming(JNIEnv*, jclass,
                                                                                         jlong handle) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->camera_mutex);
  return s->camera && s->camera->streaming() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeGridJson(JNIEnv* env, jclass, jlong handle) {
  return to_jstring(env, grid_json(state(handle)->engine->latest_grid(), monotonic_now_ns()));
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeStatsJson(JNIEnv* env, jclass, jlong handle) {
  return to_jstring(env, stats_json(state(handle)->engine->stats()));
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeDeviceSummary(JNIEnv* env, jclass,
                                                                                      jlong handle) {
  return to_jstring(env, state(handle)->engine->device_summary());
}

// 0 = 配置里没设定（待 Hsinlung 定），1 = flat，2 = raised
JNIEXPORT jint JNICALL Java_com_lingtouch_companion_NativeCore_nativeConfigUnknownPolicy(JNIEnv*, jclass,
                                                                                         jlong handle) {
  const auto& p = state(handle)->engine->config().tactile.unknown_cell_policy;
  return p ? static_cast<jint>(*p) : 0;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeConfigText(JNIEnv* env, jclass, jlong handle) {
  return to_jstring(env, format_config(state(handle)->engine->config()));
}

// 最新栅格 → 15 字节旧板帧。policy 必须是 1（flat）或 2（raised），否则返回 null，原因见 nativeLastError。
JNIEXPORT jbyteArray JNICALL Java_com_lingtouch_companion_NativeCore_nativeEncodeLatest(JNIEnv* env, jclass,
                                                                                        jlong handle, jint policy) {
  NativeState* s = state(handle);
  Result<LegacyFrame> f = s->engine->encode_legacy(s->engine->latest_grid(), static_cast<UnknownCellPolicy>(policy));
  if (!f) {
    s->set_error(f.error());
    return nullptr;
  }
  jbyteArray out = env->NewByteArray(kLegacyFrameBytes);
  env->SetByteArrayRegion(out, 0, kLegacyFrameBytes, reinterpret_cast<const jbyte*>(f.value().data()));
  return out;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeLastError(JNIEnv* env, jclass, jlong handle) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->error_mutex);
  return to_jstring(env, s->last_error);
}

// 对最近一帧做平面检查（对着平整的墙或斜看地面时用）
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativePlaneCheck(JNIEnv* env, jclass, jlong handle) {
  Engine& e = *state(handle)->engine;
  DepthFrame frame;
  if (!e.latest_frame(&frame)) return to_jstring(env, "还没有收到帧");
  const std::optional<CameraIntrinsics> in = e.intrinsics();
  if (!in) return to_jstring(env, "没有可用内参");
  return to_jstring(env, format_plane_check(check_planarity(frame, *in, e.config().depth, 0.5)));
}

// 把最近一帧原始深度存到 path（真机验收第 1 条：拿到电脑上与厂家 SDK 的帧比对）
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeSaveLatestFrame(JNIEnv* env, jclass,
                                                                                        jlong handle, jstring path) {
  const char* p = env->GetStringUTFChars(path, nullptr);
  const std::string file(p);
  env->ReleaseStringUTFChars(path, p);
  Status s = state(handle)->engine->save_latest_frame(file);
  return s ? nullptr : to_jstring(env, s.message);
}

// 对帧文件算栅格（真机验收第 3 条：两个平台、电脑比对摘要）。返回栅格 JSON，失败时返回 {"error": …}
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeProcessFrameFile(JNIEnv* env, jclass,
                                                                                         jlong handle, jstring path) {
  const char* p = env->GetStringUTFChars(path, nullptr);
  const std::string file(p);
  env->ReleaseStringUTFChars(path, p);
  Result<OccupancyGrid> g = state(handle)->engine->process_frame_file(file);
  if (!g) return to_jstring(env, "{\"error\":\"" + json_escape(g.error()) + "\"}");
  return to_jstring(env, grid_json(g.value(), g.value().capture_time_ns));
}

JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativeSetColorEnabled(
    JNIEnv*,jclass,jlong h,jboolean enabled) { state(h)->engine->set_color_enabled(enabled); }

JNIEXPORT jobject JNICALL Java_com_lingtouch_companion_NativeCore_nativeLatestFindPair(
    JNIEnv* env,jclass,jlong h,jlong after) {
  auto* s=state(h);std::lock_guard<std::mutex> lock(s->find_pair_mutex);
  if(!s->engine->latest_color(&s->find_pair,static_cast<uint64_t>(after))) return nullptr;
  const auto& pair=s->find_pair;
  jbyteArray jpeg=env->NewByteArray(static_cast<jsize>(pair.jpeg.size()));
  env->SetByteArrayRegion(jpeg,0,static_cast<jsize>(pair.jpeg.size()),reinterpret_cast<const jbyte*>(pair.jpeg.data()));
  jclass cls=env->FindClass("com/lingtouch/companion/FindPair");
  jmethodID ctor=env->GetMethodID(cls,"<init>","(JD[B)V");
  jobject out=env->NewObject(cls,ctor,static_cast<jlong>(pair.frame_id),
      static_cast<jdouble>((monotonic_now_ns()-pair.capture_time_ns)/1000000.0),jpeg);
  env->DeleteLocalRef(jpeg);env->DeleteLocalRef(cls);return out;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeLocateFind(
    JNIEnv* env,jclass,jlong h,jlong id,jdouble x0,jdouble y0,jdouble x1,jdouble y1,
    jbyteArray rgba,jint category,jboolean temporal,jboolean reset) {
  auto* s=state(h);std::lock_guard<std::mutex> lock(s->find_pair_mutex);
  if(static_cast<uint64_t>(id)!=s->find_pair.frame_id)
    return to_jstring(env,"{\"ok\":false,\"reason\":\"图像帧已失效\"}");
  auto bytes=env->GetArrayLength(rgba);auto* pixels=env->GetByteArrayElements(rgba,nullptr);
  if(!pixels) return nullptr;
  auto result=s->engine->locate_find(s->find_pair,reinterpret_cast<const uint8_t*>(pixels),
      static_cast<size_t>(bytes),FindBox{x0,y0,x1,y1},.05,true,category==39||category==41,category,temporal,reset);
  env->ReleaseByteArrayElements(rgba,pixels,JNI_ABORT);
  return to_jstring(env,find_json(result));
}

}  // extern "C"
