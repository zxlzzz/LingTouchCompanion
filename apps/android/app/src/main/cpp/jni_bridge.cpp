// Kotlin（com.lingtouch.companion.NativeCore）↔ 核心。只做转换，不放业务逻辑。
#include <jni.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <sstream>

#ifdef __ANDROID__
#include <android/log.h>
#endif

#include "../../../../../common/imu_input.h"
#include "../../../../../common/debug_recording.h"
#include "../../../../../common/rotation_session.h"
#include "lingtouch/config.h"
#include "lingtouch/engine.h"
#include "lingtouch/modules.h"
#include "android_usb_transport.h"
#include "cs30_sensor_adapter.h"
#include "lingtouch/perception/pipeline.h"
#include "lingtouch/report_json.h"
#include "lingtouch/interaction.h"
#include "find_runtime.h"
#include "lingtouch/find_range.h"

using namespace lingtouch;

namespace {

// 最近的取流日志，界面直接显示，排查不依赖 adb
std::mutex g_log_mutex;
std::deque<std::string> g_log;

void log_line(const std::string& message) {
  {
    std::lock_guard<std::mutex> lock(g_log_mutex);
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
  std::unique_ptr<Interaction> interaction;
  android_find::Context find_context;
  std::unique_ptr<FindView> find;
  uint64_t find_epoch=0,find_after=0;
  ImuInput imu;
  DebugRecording recording;
  RotationSession rotation{"android_live"};
  std::mutex camera_mutex;
  std::unique_ptr<AndroidCs30SensorAdapter> camera;
  AndroidUsbTransport* transport=nullptr; // Valid only while camera_mutex owns camera.
  CameraStreamProfile camera_profile;
  CameraStatus camera_status;
  bool camera_receiving=false;
  uint64_t preview_epoch=0;
  uint64_t received_frames=0,capture_frame=0,preview_copies=0;
  int64_t last_capture_ns=0,last_depth_sample_ns=0;
  std::string camera_diagnostics="相机未连接";
  std::mutex error_mutex;
  std::string last_error;

  void set_error(const std::string& e) {
    std::lock_guard<std::mutex> lock(error_mutex);
    last_error = e;
  }
  void set_camera_status(const CameraStatus& status,bool receiving=false) {
    std::lock_guard<std::mutex> lock(error_mutex);camera_status=status;camera_receiving=receiving;
  }
  void reset_capture() {
    engine->reset_stream();
    interaction->invalidate();
    std::lock_guard<std::mutex> lock(error_mutex);
    rotation.reset("camera_stream_reset");
    camera_receiving=false;++preview_epoch;
    received_frames=capture_frame=preview_copies=0;
    last_capture_ns=last_depth_sample_ns=0;
  }
};

class JniUsbHost {
 public:
  JavaVM* vm=nullptr;
  jobject host=nullptr;
  jmethodID list=nullptr,authorized=nullptr,open=nullptr,close=nullptr;
  struct Scope {
    JavaVM* vm;JNIEnv* env=nullptr;bool attached=false;
    explicit Scope(JavaVM* v):vm(v) {
      if(vm->GetEnv(reinterpret_cast<void**>(&env),JNI_VERSION_1_6)==JNI_EDETACHED) {
#ifdef __ANDROID__
        attached=vm->AttachCurrentThread(&env,nullptr)==JNI_OK;
#else
        attached=vm->AttachCurrentThread(reinterpret_cast<void**>(&env),nullptr)==JNI_OK;
#endif
      }
    }
    ~Scope(){if(attached)vm->DetachCurrentThread();}
  };
  ~JniUsbHost(){Scope scope(vm);if(scope.env && host)scope.env->DeleteGlobalRef(host);}
  bool initialize(JNIEnv* env,jobject object) {
    env->GetJavaVM(&vm);host=env->NewGlobalRef(object);
    jclass type=env->GetObjectClass(object);
    list=env->GetMethodID(type,"usbDeviceIds","()[Ljava/lang/String;");
    authorized=env->GetMethodID(type,"usbAuthorized","(Ljava/lang/String;)Z");
    open=env->GetMethodID(type,"usbOpenFd","(Ljava/lang/String;)I");
    close=env->GetMethodID(type,"usbCloseFd","()V");env->DeleteLocalRef(type);
    if(env->ExceptionCheck()){env->ExceptionClear();return false;}
    return host && list && authorized && open && close;
  }
  CameraStatus enumerate(std::vector<CameraUsbDevice>& devices) {
    Scope scope(vm);auto* env=scope.env;
    if(!env)return {CameraCode::kIoError,"无法访问 Android USB 服务"};
    auto ids=static_cast<jobjectArray>(env->CallObjectMethod(host,list));
    if(env->ExceptionCheck()){env->ExceptionClear();return {CameraCode::kIoError,"枚举 Android USB 设备失败"};}
    std::vector<CameraUsbDevice> found;
    if(ids)for(jsize i=0;i<env->GetArrayLength(ids);++i) {
      auto id=static_cast<jstring>(env->GetObjectArrayElement(ids,i));
      const char* text=env->GetStringUTFChars(id,nullptr);
      if(!text){env->DeleteLocalRef(id);env->DeleteLocalRef(ids);return {CameraCode::kIoError,"读取 USB 设备 ID 失败"};}
      std::string name=text;env->ReleaseStringUTFChars(id,text);
      const bool allowed=env->CallBooleanMethod(host,authorized,id)==JNI_TRUE;
      env->DeleteLocalRef(id);
      if(env->ExceptionCheck()){env->ExceptionClear();env->DeleteLocalRef(ids);return {CameraCode::kIoError,"检查 USB 授权失败"};}
      found.push_back({std::move(name),allowed});
    }
    if(ids)env->DeleteLocalRef(ids);devices=std::move(found);return {};
  }
  CameraStatus open_fd(const std::string& id,int& fd) {
    Scope scope(vm);auto* env=scope.env;
    if(!env)return {CameraCode::kOpenFailed,"Android USB 服务不可用"};
    const auto value=env->NewStringUTF(id.c_str());
    const int result=env->CallIntMethod(host,open,value);env->DeleteLocalRef(value);
    if(env->ExceptionCheck()){env->ExceptionClear();return {CameraCode::kOpenFailed,"Android 打开 USB 连接异常"};}
    if(result==-2)return {CameraCode::kPermissionDenied,"USB 尚未授权，请在前台重新连接并授权"};
    if(result==-3)return {CameraCode::kDeviceNotFound,"USB 设备已移除，请重新枚举"};
    if(result==-4)return {CameraCode::kInvalidState,"旧 USB 连接仍在等待取消完成，禁止提前关闭或替换 FD"};
    if(result<0)return {CameraCode::kOpenFailed,"无法打开或接管 USB 接口，请检查占用、线材和供电"};
    fd=result;return {};
  }
  void close_fd() {
    Scope scope(vm);if(!scope.env)return;scope.env->CallVoidMethod(host,close);
    if(scope.env->ExceptionCheck())scope.env->ExceptionClear();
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

JNIEXPORT jlong JNICALL Java_com_lingtouch_companion_NativeCore_nativeCreate(JNIEnv*, jclass) {
  Result<Config> config = default_config();
  if (!config) {
    create_error() = "默认参数有误：" + config.error();
    log_line(create_error());
    return 0;
  }
  auto* s = new NativeState();
  s->engine = std::make_unique<Engine>(config.value());
  s->interaction = std::make_unique<Interaction>(config.value());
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
    s->transport=nullptr;s->camera.reset();
  }
  const auto recording_stop = s->recording.stop(s->imu);
  if (!recording_stop) log_line(recording_stop.message);
  delete s;
}

JNIEXPORT jlong JNICALL Java_com_lingtouch_companion_NativeCore_nativeImuTimeNs(JNIEnv*, jclass) {
  return monotonic_time_ns();
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeStartImu(JNIEnv* env, jclass, jlong handle) {
  auto* s = state(handle);
  s->rotation.reset("imu_start");
  const Status started = s->recording.start_imu(s->imu, [s](const ImuSample& sample) { s->rotation.push(sample); });
  return started ? nullptr : to_jstring(env, started.message);
}

JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativeStopImu(JNIEnv*, jclass, jlong handle) {
  auto* s = state(handle); s->recording.stop_imu(s->imu);
  s->rotation.reset("imu_stop");
  s->recording.reset_imu_grid(*s->engine);
}

JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativePushImuNotify(
    JNIEnv* env, jclass, jlong handle, jbyteArray bytes, jlong received_ns) {
  const jsize size = env->GetArrayLength(bytes);
  if (size == 0) {
    auto* s = state(handle); s->recording.imu_notify(s->imu,nullptr,0,received_ns); return;
  }
  jbyte* data = env->GetByteArrayElements(bytes, nullptr);
  if (data == nullptr) return;
  auto* s = state(handle);
  s->recording.imu_notify(s->imu, reinterpret_cast<const uint8_t*>(data), static_cast<size_t>(size), received_ns);
  env->ReleaseByteArrayElements(bytes, data, JNI_ABORT);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeConfigureRotation(
    JNIEnv* env, jclass, jlong handle, jstring text) {
  const char* raw = env->GetStringUTFChars(text, nullptr);
  if (!raw) return nullptr; // JVM has a pending allocation exception.
  const std::string config(raw);
  env->ReleaseStringUTFChars(text, raw);
  const auto result = state(handle)->rotation.configure_text(config);
  return result ? nullptr : to_jstring(env, result.message);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeConfigureImuDepth(
    JNIEnv* env, jclass, jlong handle, jstring axes, jdouble height) {
  const char* raw = env->GetStringUTFChars(axes, nullptr);
  if (!raw) return nullptr;
  const std::string mount(raw);
  env->ReleaseStringUTFChars(axes, raw);
  auto* s = state(handle);
  const auto result = s->recording.configure_imu_depth(*s->engine, s->rotation, mount, height);
  if (result) s->interaction->invalidate();
  return result ? nullptr : to_jstring(env, result.message);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeReferenceRotation(
    JNIEnv* env, jclass, jlong handle) {
  auto* s = state(handle);
  const auto result = s->rotation.level_reference(monotonic_time_ns());
  if (result) s->recording.reset_imu_grid(*s->engine);
  return result ? nullptr : to_jstring(env, result.message);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeRotationSnapshot(
    JNIEnv* env, jclass, jlong handle) {
  auto* s = state(handle);
  std::lock_guard<std::mutex> lock(s->error_mutex);
  return to_jstring(env, s->rotation.snapshot(s->capture_frame, s->last_capture_ns,
                                            monotonic_time_ns(), s->camera_receiving));
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeStartRotationLog(
    JNIEnv* env, jclass, jlong handle, jstring path) {
  const char* raw = env->GetStringUTFChars(path, nullptr);
  if (!raw) return nullptr;
  const std::string file(raw);
  env->ReleaseStringUTFChars(path, raw);
  auto* s = state(handle);
  const auto result = s->rotation.start_log(file);
  if (result) s->recording.reset_imu_grid(*s->engine);
  return result ? nullptr : to_jstring(env, result.message);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeStopRotationLog(
    JNIEnv* env, jclass, jlong handle) {
  const auto result = state(handle)->rotation.stop_log();
  return result ? nullptr : to_jstring(env, result.message);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeLatestImu(JNIEnv* env, jclass, jlong handle) {
  auto* s = state(handle); return to_jstring(env, s->recording.latest_imu(s->imu));
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeStartRecording(
    JNIEnv* env, jclass, jlong handle, jstring directory, jstring note) {
  const char* path = env->GetStringUTFChars(directory, nullptr);
  if (!path) return nullptr;
  const std::string saved_path(path); env->ReleaseStringUTFChars(directory, path);
  const char* comment = env->GetStringUTFChars(note, nullptr);
  if (!comment) return nullptr;
  const std::string saved_note(comment); env->ReleaseStringUTFChars(note, comment);
  auto* s = state(handle);
  const auto result = s->recording.start(*s->engine, saved_path, saved_note);
  if (result) s->interaction->invalidate();
  return result ? nullptr : to_jstring(env, result.message);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeStopRecording(JNIEnv* env, jclass, jlong handle) {
  auto* s = state(handle);
  const auto result = s->recording.stop(s->imu);
  return result ? nullptr : to_jstring(env, result.message);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeRecordingStats(JNIEnv* env, jclass, jlong handle) {
  return to_jstring(env, state(handle)->recording.stats_json());
}

// 返回 null 表示成功，否则是错误说明。fd 来自 UsbDeviceConnection.getFileDescriptor()，由 Kotlin 侧关闭。
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeOpenCamera(JNIEnv* env, jclass, jlong handle,
                                                                                   jobject host,jstring device_id,
                                                                                   jboolean with_color) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->camera_mutex);
  if(s->camera){const auto closed=s->camera->close_device();
    if(!closed){s->set_camera_status(closed);return to_jstring(env,closed.message);}}
  s->transport=nullptr;s->camera.reset();
  s->reset_capture();
  auto platform=std::make_shared<JniUsbHost>();
  if(!platform->initialize(env,host))return to_jstring(env,"USB 平台桥接初始化失败");
  AndroidUsbHost callbacks;
  callbacks.enumerate=[platform](auto& out){return platform->enumerate(out);};
  callbacks.open_fd=[platform](const auto& id,int& fd){return platform->open_fd(id,fd);};
  callbacks.close_fd=[platform]{platform->close_fd();};callbacks.log=log_line;
  auto transport=std::make_unique<AndroidUsbTransport>(std::move(callbacks));s->transport=transport.get();
  s->camera=std::make_unique<AndroidCs30SensorAdapter>(std::move(transport),
      [s](const FrameBundle& frame){
        const auto result=s->recording.frame(*s->engine, frame, &s->rotation);
        if(result) {
          std::lock_guard<std::mutex> lock(s->error_mutex);
          s->camera_status={CameraCode::kOk,frame.color?"正在接收深度和彩色":"正在接收深度"};
          s->camera_receiving=true;++s->received_frames;s->capture_frame=frame.depth.frame_id;
          s->last_capture_ns=frame.depth.capture_time_ns;
        } else s->set_camera_status({CameraCode::kStreamInterrupted,result.message});
      },[s]{s->reset_capture();});
  const char* raw=env->GetStringUTFChars(device_id,nullptr);
  if(!raw){s->transport=nullptr;s->camera.reset();return to_jstring(env,"无法读取设备 ID");}
  const std::string id=raw;env->ReleaseStringUTFChars(device_id,raw);
  std::vector<std::string> ids;auto started=s->camera->find_devices(ids);
  if(started)started=s->camera->open_device(id,[s](const CameraStatus& status){s->set_camera_status(status);log_line(status.message);});
  s->camera_profile={with_color?CameraStreamMode::kDepthRgb:CameraStreamMode::kDepth,{640,480},std::nullopt};
  if(with_color)s->camera_profile.color=CameraResolution{960,540};
  s->set_camera_status({CameraCode::kOk,"已发起取流，等待完整帧和标定"});
  if(started)started=s->camera->start_streaming(s->camera_profile);
  if(!started){s->set_camera_status(started);log_line(started.message);return to_jstring(env,started.message);}
  std::shared_ptr<const CameraCalibration> calibration;
  const auto calibration_status=s->camera->get_calibration(calibration);
  if(!calibration_status) {
    std::lock_guard<std::mutex> error(s->error_mutex);
    if(s->camera_status.code==CameraCode::kOk)s->camera_status=calibration_status;
  }
  log_line(s->camera->diagnostics());
  return nullptr;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeUsbLog(JNIEnv* env, jclass) {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  std::string text;
  for (const std::string& line : g_log) text += line + "\n";
  return to_jstring(env, text);
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeCloseCamera(JNIEnv* env, jclass, jlong handle) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->camera_mutex);
  if(s->camera)log_line("停止采集："+s->camera->diagnostics());
  if(s->camera){const auto closed=s->camera->close_device();
    if(!closed){s->set_camera_status(closed);return to_jstring(env,closed.message);}}
  s->transport=nullptr;s->camera.reset(); // Host closes borrowed fd only after real drain.
  s->reset_capture();
  s->set_camera_status({CameraCode::kOk,"未连接"});
  return nullptr;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeResetCamera(JNIEnv* env, jclass, jlong handle) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->camera_mutex);
  if (!s->camera) return to_jstring(env, "相机没有打开");
  CameraStatus r=s->camera->stop_streaming();
  s->set_camera_status({CameraCode::kOk,"已发起取流，等待完整帧和标定"});
  if(r)r=s->camera->start_streaming(s->camera_profile);
  if(!r)s->set_camera_status(r);
  return r ? nullptr : to_jstring(env, r.message);
}

JNIEXPORT jboolean JNICALL Java_com_lingtouch_companion_NativeCore_nativeCameraStreaming(JNIEnv*, jclass,
                                                                                         jlong handle) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->error_mutex);
  return s->camera_receiving ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeCameraStatus(JNIEnv* env,jclass,jlong handle) {
  auto* s=state(handle);std::lock_guard<std::mutex> lock(s->error_mutex);return to_jstring(env,s->camera_status.message);
}
JNIEXPORT jint JNICALL Java_com_lingtouch_companion_NativeCore_nativeCameraCode(JNIEnv*,jclass,jlong handle) {
  auto* s=state(handle);std::lock_guard<std::mutex> lock(s->error_mutex);return jint(s->camera_status.code);
}

JNIEXPORT jlong JNICALL Java_com_lingtouch_companion_NativeCore_nativeCameraEpoch(JNIEnv*,jclass,jlong handle) {
  auto* s=state(handle);std::lock_guard<std::mutex> lock(s->error_mutex);return jlong(s->preview_epoch);
}
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeCameraMetrics(JNIEnv* env,jclass,jlong handle) {
  auto* s=state(handle);std::lock_guard<std::mutex> lock(s->error_mutex);std::ostringstream out;
  out<<"{\"transport\":\"fd\",\"epoch\":"<<s->preview_epoch<<",\"receiving\":"<<(s->camera_receiving?"true":"false")
     <<",\"received\":"<<s->received_frames<<",\"captureFrame\":"<<s->capture_frame<<",\"previewCopies\":"<<s->preview_copies
     <<",\"captureAgeMs\":"<<(s->last_capture_ns?double(monotonic_now_ns()-s->last_capture_ns)/1e6:-1)<<"}";
  return to_jstring(env,out.str());
}

// Called on the service's serialized camera worker, never during teardown.
// Binary arrays avoid string/base64 conversions and JNI's array lengths are
// used as element counts; no Harmony NAPI TypedArray assumptions are shared.
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeFindTick(
    JNIEnv* env,jclass,jlong handle,jobject runtime,jstring model_dir,jstring query) {
  const char* name=env->GetStringUTFChars(query,nullptr);
  if (!name) return nullptr;
  std::string target(name);
  env->ReleaseStringUTFChars(query,name);
  auto* s=state(handle);
  auto cls=env->GetObjectClass(runtime);
  // Keep the Java runtime alive for the whole FindView session.  The backend
  // is reused across ticks, so a local JNI reference (or clearing the context
  // at the end of this call) makes all later inferences silently fail.
  if (!s->find_context.runtime) s->find_context.runtime=env->NewGlobalRef(runtime);
  s->find_context.env=env;
  s->find_context.load=env->GetMethodID(cls,"load","(Ljava/lang/String;I)V");
  s->find_context.predict=env->GetMethodID(cls,"predict","([B[J)[Ljava/lang/Object;");
  s->find_context.specs=env->GetMethodID(cls,"specs","(Z)[Ljava/lang/Object;");
  s->find_context.close=env->GetMethodID(cls,"close","()V");
  const auto decode=env->GetMethodID(cls,"decode","([BII)[B");
  env->DeleteLocalRef(cls);
  if (android_find::failed(env) || !s->find_context.load || !s->find_context.predict ||
      !s->find_context.specs || !s->find_context.close || !decode) return to_jstring(env,"Android 推理接口不可用");

  FrameBundle frame;
  uint64_t epoch;
  {
    std::lock_guard<std::mutex> camera(s->camera_mutex);
    if (!s->camera) return to_jstring(env,"寻物失败：相机对象为空");
    {
      std::lock_guard<std::mutex> lock(s->error_mutex);
      if (!s->camera_receiving) return to_jstring(env,"寻物等待：相机尚未开始接收帧");
      epoch=s->preview_epoch;
    }
    if (epoch!=s->find_epoch) {
      s->find_after=0;
      s->find_epoch=epoch;
      s->find.reset();
    }
    if (!s->camera->get_latest_frame(s->find_after,frame)) return to_jstring(env,"寻物等待：暂无新帧");
    s->find_after=frame.depth.frame_id;
  }
  if (!frame.color || frame.color->jpeg.empty()) return to_jstring(env,"寻物失败：当前帧没有彩色图");
  const auto grid=s->engine->latest_grid();
  GroundEstimate ground;
  if (std::abs(grid.capture_time_ns-frame.depth.capture_time_ns)<150000000) ground=grid.ground;
  if (!s->find) {
    auto config=default_config();
    if (!config) return to_jstring(env,config.error());
    auto view=make_find_view(config.value(),[s] {
      return std::make_unique<android_find::Backend>(s->find_context);
    });
    const char* path=env->GetStringUTFChars(model_dir,nullptr);
    if (!path) return nullptr;
    const auto load=view->load(path);
    env->ReleaseStringUTFChars(model_dir,path);
    if (!load) return to_jstring(env,load.message);
    s->find=std::move(view);
  }
  const auto started=s->find->start(target);
  if (!started) return to_jstring(env,started.message);
  const auto& rgb=*frame.color;
  auto jpeg=env->NewByteArray(jsize(rgb.jpeg.size()));
  if (!jpeg) return nullptr;
  env->SetByteArrayRegion(jpeg,0,jsize(rgb.jpeg.size()),reinterpret_cast<const jbyte*>(rgb.jpeg.data()));
  auto rgba=static_cast<jbyteArray>(env->CallObjectMethod(runtime,decode,jpeg,
      jint(rgb.resolution.width),jint(rgb.resolution.height)));
  if (android_find::failed(env) || !rgba) {
    s->find->reset();
    return to_jstring(env,"JPEG 解码失败");
  }
  RgbaImage color{rgb.resolution.width,rgb.resolution.height,{}};
  color.data.resize(env->GetArrayLength(rgba));
  env->GetByteArrayRegion(rgba,0,jsize(color.data.size()),reinterpret_cast<jbyte*>(color.data.data()));
  if (android_find::failed(env)) return to_jstring(env,"读取 RGBA 失败");
  FindDiagnostics diagnostics;
  auto result=s->find->process(frame,color,ground,&diagnostics);
  {
    std::lock_guard<std::mutex> lock(s->error_mutex);
    if (!s->camera_receiving || s->preview_epoch!=epoch) return nullptr;
  }
  if (!result) return to_jstring(env,result.error());
  FindUpdate range;
  finding::Hit hit{};
  const auto& d=diagnostics;
  diagnostics.depth_valid=d.candidate && finding::sample(frame,{d.center_x,d.center_y,d.box_w,d.box_h},hit);
  diagnostics.ground_valid=d.depth_valid && finding::horizontal(hit,ground,range);
  std::ostringstream diag;
  diag << "FIND_DIAG target=" << target
       << " calibration=" << (frame.calibration && frame.calibration->color ? "yes" : "no")
       << " depth_mm=" << hit.z
       << " distance_cm=" << (d.ground_valid ? std::lround(range.distance_m*100) : 0)
       << " frame=" << frame.depth.frame_id
       << " color=ok model=" << diagnostics.model
       << " inference=ok score=" << diagnostics.score
       << " cx=" << diagnostics.center_x
       << " cy=" << diagnostics.center_y
       << " candidate=" << (diagnostics.candidate ? "yes" : "no")
       << " depth=" << (diagnostics.depth_valid ? "ok" : "invalid")
       << " ground=" << (diagnostics.ground_valid ? "ok" : "invalid")
       << " confirmed=" << (diagnostics.confirmed ? "yes" : "no")
       << " result=" << (diagnostics.candidate ? "seen" : "no_candidate")
       << " ui=updated detail=" << diagnostics.detail;
  log_line(diag.str());
  // Surface a successful tick as well as errors.  The UI previously kept the
  // initial "waiting for detection" text because successful frames returned
  // null, making it impossible to tell whether inference was running.
  return to_jstring(env, diag.str());
}

JNIEXPORT jobject JNICALL Java_com_lingtouch_companion_NativeCore_nativeCameraPreview(
    JNIEnv* env,jclass,jlong handle,jlong after,jint channels) {
  const auto started=monotonic_now_ns();
  if(channels<1 || channels>3)return nullptr;
  auto* s=state(handle);FrameBundle frame;uint64_t epoch=0;
  std::lock_guard<std::mutex> camera(s->camera_mutex);
  // Pull the newest immutable capture through the existing SensorAdapter
  // contract. The one depth+JPEG copy runs on the preview/control worker, not
  // on the packet receiver, and avoids retaining last poll's older capture.
  if(after<0 || !s->camera)return nullptr;
  bool inspect=false;
  {
    std::lock_guard<std::mutex> lock(s->error_mutex);
    if(!s->camera_receiving)return nullptr;
    epoch=s->preview_epoch;
  }
  if(!s->camera->get_latest_frame(uint64_t(after),frame))return nullptr;
  {
    std::lock_guard<std::mutex> lock(s->error_mutex);
    if(!s->camera_receiving || epoch!=s->preview_epoch)return nullptr;
    ++s->preview_copies;
    if((channels&2) && (!s->last_depth_sample_ns || started-s->last_depth_sample_ns>=5000000000LL)){
      inspect=true;s->last_depth_sample_ns=started;}
  }
  const auto& depth=frame.depth;
  const int step=(depth.width+319)/320;
  const int w=(depth.width+step-1)/step,h=(depth.height+step-1)/step;
  std::vector<jint> argb((channels&2)?size_t(w)*h:0);
  if(channels&2)for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
    const uint32_t mm=depth.depth_mm[size_t(y*step)*depth.width+x*step];
    const uint32_t gray=mm>=100 && mm<=5000?255-(mm-100)*223/4900:0;
    argb[size_t(y)*w+x]=jint(0xff000000u|gray*0x010101u);
  }
  const bool color=(channels&1) && frame.color;
  const auto jpeg=env->NewByteArray(color?jsize(frame.color->jpeg.size()):0);
  if(!jpeg)return nullptr;
  if(color)env->SetByteArrayRegion(jpeg,0,jsize(frame.color->jpeg.size()),
      reinterpret_cast<const jbyte*>(frame.color->jpeg.data()));
  const auto pixels=env->NewIntArray(jsize(argb.size()));
  if(!pixels)return nullptr;
  env->SetIntArrayRegion(pixels,0,jsize(argb.size()),argb.data());
  std::string summary;
  if(inspect){
    size_t zero=0,in_range=0,non_black=0;uint32_t min=65536,max=0,hash=2166136261u;
    for(const auto mm:depth.depth_mm){if(!mm){++zero;continue;}
      min=std::min(min,uint32_t(mm));max=std::max(max,uint32_t(mm));if(mm>=100 && mm<=5000)++in_range;}
    for(const auto pixel:argb){const auto gray=uint32_t(pixel)&255u;if(gray)++non_black;hash=(hash^gray)*16777619u;}
    std::ostringstream out;out<<"{\"frameId\":"<<depth.frame_id<<",\"pixels\":"<<depth.depth_mm.size()
      <<",\"zero\":"<<zero<<",\"inRange\":"<<in_range<<",\"minMm\":"<<(min==65536?0:min)
      <<",\"maxMm\":"<<max<<",\"previewPixels\":"<<argb.size()<<",\"nonBlack\":"<<non_black<<",\"grayHash\":"<<hash<<"}";
    summary=out.str();log_line("[LTCameraDepthNative] "+summary);
  }
  const auto type=env->FindClass("com/lingtouch/companion/CameraPreviewFrame");
  if(!type)return nullptr;
  const auto constructor=env->GetMethodID(type,"<init>","(JJ[B[IIIDDLjava/lang/String;)V");
  const auto finished=monotonic_now_ns();
  return constructor?env->NewObject(type,constructor,jlong(epoch),jlong(depth.frame_id),jpeg,pixels,jint(w),jint(h),
      jdouble(double(finished-depth.capture_time_ns)/1e6),jdouble(double(finished-started)/1e6),to_jstring(env,summary)):nullptr;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeGridJson(JNIEnv* env, jclass, jlong handle) {
  state(handle)->interaction->update(state(handle)->engine->latest_grid());
  return to_jstring(env, grid_json(state(handle)->engine->latest_grid(), monotonic_now_ns()));
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeStatsJson(JNIEnv* env, jclass, jlong handle) {
  return to_jstring(env, stats_json(state(handle)->engine->stats()));
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeDeviceSummary(JNIEnv* env, jclass,
                                                                                      jlong handle) {
  auto* s=state(handle);
  // UI polling must never wait behind a multi-second USB control request.
  std::unique_lock<std::mutex> camera(s->camera_mutex,std::try_to_lock);
  if(camera.owns_lock()) {
    const std::string snapshot=s->camera?s->camera->diagnostics()+(s->transport?"；"+s->transport->diagnostics():""):"相机未连接";
    std::lock_guard<std::mutex> error(s->error_mutex);s->camera_diagnostics=snapshot;
  }
  std::lock_guard<std::mutex> error(s->error_mutex);return to_jstring(env,s->camera_diagnostics);
}

// 0 = 配置里留空，1 = flat，2 = raised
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

// 最新栅格 → 新板（PCB1_2）10 字节；出行图按 C4-AI 决赛版拼帧，同时凸起上限取自配置 tactile.max_raised_dots
JNIEXPORT jbyteArray JNICALL Java_com_lingtouch_companion_NativeCore_nativeEncodeLatestPcb12(JNIEnv* env, jclass,
                                                                                             jlong handle, jint policy) {
  NativeState* s = state(handle);
  s->interaction->update(s->engine->latest_grid());
  Result<Pcb12Encoded> f = s->interaction->encode(static_cast<UnknownCellPolicy>(policy));
  if (!f) {
    s->set_error(f.error());
    return nullptr;
  }
  jbyteArray out = env->NewByteArray(kPcb12Modules);
  env->SetByteArrayRegion(out, 0, kPcb12Modules, reinterpret_cast<const jbyte*>(f.value().bytes.data()));
  return out;
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeLastError(JNIEnv* env, jclass, jlong handle) {
  NativeState* s = state(handle);
  std::lock_guard<std::mutex> lock(s->error_mutex);
  return to_jstring(env, s->last_error);
}

// 对最近一帧做平面检查（对着平整的墙或斜看地面时用）
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativePlaneCheck(JNIEnv* env, jclass, jlong handle) {
  if (state(handle)->recording.active()) return to_jstring(env,"录制中，算法暂停");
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
  if (state(handle)->recording.active()) return to_jstring(env,"{\"error\":\"录制中，算法暂停\"}");
  const char* p = env->GetStringUTFChars(path, nullptr);
  const std::string file(p);
  env->ReleaseStringUTFChars(path, p);
  Result<OccupancyGrid> g = state(handle)->engine->process_frame_file(file);
  if (!g) return to_jstring(env, "{\"error\":\"" + json_escape(g.error()) + "\"}");
  return to_jstring(env, grid_json(g.value(), g.value().capture_time_ns));
}

JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeInteractionState(JNIEnv* env,jclass,jlong handle) {
  auto* s=state(handle);s->interaction->update(s->engine->latest_grid());
  return to_jstring(env,s->interaction->state_json());
}
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeSubmitText(JNIEnv* env,jclass,jlong handle,jstring text) {
  if(!text)return to_jstring(env,"指令不能为空");
  const char* p=env->GetStringUTFChars(text,nullptr);if(!p)return nullptr;
  const std::string value(p);env->ReleaseStringUTFChars(text,p);
  const auto result=state(handle)->interaction->text(value);return result?nullptr:to_jstring(env,result.message);
}
JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativeHandleButton(JNIEnv*,jclass,jlong handle) {
  state(handle)->interaction->button();
}
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeLoadSpeech(JNIEnv* env,jclass,jlong handle,jstring root) {
  if(!root)return to_jstring(env,"语音资源路径为空");
  const char* p=env->GetStringUTFChars(root,nullptr);if(!p)return nullptr;
  const std::string path(p);env->ReleaseStringUTFChars(root,p);
  const auto result=state(handle)->interaction->load_speech(path);return result?nullptr:to_jstring(env,result.message);
}
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeBeginSpeech(JNIEnv* env,jclass,jlong handle,jboolean wait_for_wake) {
  const auto result=state(handle)->interaction->begin_listening(wait_for_wake==JNI_TRUE);return result?nullptr:to_jstring(env,result.message);
}
JNIEXPORT void JNICALL Java_com_lingtouch_companion_NativeCore_nativeCancelSpeech(JNIEnv*,jclass,jlong handle) {
  state(handle)->interaction->cancel_listening();
}
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeAcceptSpeech(JNIEnv* env,jclass,jlong handle,jbyteArray data) {
  if(!data)return to_jstring(env,"录音数据为空");
  const auto n=env->GetArrayLength(data);if(n%2 || n>64000)return to_jstring(env,"录音批次长度无效");
  std::vector<jbyte> bytes(static_cast<size_t>(n));env->GetByteArrayRegion(data,0,n,bytes.data());
  std::vector<int16_t> pcm(static_cast<size_t>(n/2));
  for(size_t i=0;i<pcm.size();++i)pcm[i]=static_cast<int16_t>(uint8_t(bytes[2*i])|uint16_t(uint8_t(bytes[2*i+1]))<<8);
  const auto result=state(handle)->interaction->audio(pcm.data(),pcm.size());return result?nullptr:to_jstring(env,result.error());
}
JNIEXPORT jstring JNICALL Java_com_lingtouch_companion_NativeCore_nativeFinishSpeech(JNIEnv* env,jclass,jlong handle) {
  const auto result=state(handle)->interaction->finish_listening();return result?nullptr:to_jstring(env,result.error());
}
JNIEXPORT jbyteArray JNICALL Java_com_lingtouch_companion_NativeCore_nativeSynthesize(JNIEnv* env,jclass,jlong handle,jstring text) {
  if(!text)return nullptr;const char* p=env->GetStringUTFChars(text,nullptr);if(!p)return nullptr;
  const std::string value(p);env->ReleaseStringUTFChars(text,p);
  auto result=state(handle)->interaction->speak(value);
  if(!result){state(handle)->set_error(result.error());return nullptr;}
  auto out=env->NewByteArray(static_cast<jsize>(result.value().size()));
  if(out)env->SetByteArrayRegion(out,0,static_cast<jsize>(result.value().size()),reinterpret_cast<const jbyte*>(result.value().data()));
  return out;
}
}  // extern "C"
