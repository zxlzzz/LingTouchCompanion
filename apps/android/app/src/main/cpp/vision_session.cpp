#include <jni.h>
#include <onnxruntime_cxx_api.h>
#include <vector>
#include <limits>
#include <cstring>
#include "lingtouch/modules.h"

namespace {
Ort::Env& environment() {
  static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "LingTouch");
  return env;
}
void fail(JNIEnv* env, const std::exception& ex) {
  if (!env->ExceptionCheck()) env->ThrowNew(env->FindClass("java/lang/IllegalStateException"), ex.what());
}

class OrtReaderBackend final : public lingtouch::InferenceBackend {
 public:
  std::string name() const override { return "onnx-runtime"; }
  lingtouch::Status load(const std::string& path, const lingtouch::InferenceOptions& opts) override {
    try {
      Ort::SessionOptions options;
      options.SetIntraOpNumThreads(opts.threads > 0 ? opts.threads : 2);
      session_ = std::make_unique<Ort::Session>(environment(), path.c_str(), options);
      return lingtouch::Status::success();
    } catch (const std::exception& e) { return lingtouch::Status::failure(e.what()); }
  }

  using Specs = lingtouch::Result<std::vector<lingtouch::TensorSpec>>;
  Specs input_specs() const override { return specs(true); }
  Specs output_specs() const override { return specs(false); }

  using Output = lingtouch::Result<std::vector<lingtouch::Tensor>>;
  Output run(const std::vector<lingtouch::Tensor>& inputs) override {
    if (!session_ || inputs.size()!=1 || inputs[0].type!=lingtouch::TensorType::kFloat32 ||
        inputs[0].data.size()%sizeof(float)!=0) return Output::failure("Invalid ONNX input");
    try {
      const auto& in = inputs.front();
      std::vector<float> data(in.data.size()/sizeof(float));
      std::memcpy(data.data(),in.data.data(),in.data.size());
      auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
      auto value = Ort::Value::CreateTensor<float>(memory,data.data(),data.size(),in.shape.data(),in.shape.size());
      Ort::AllocatorWithDefaultOptions allocator;
      auto output_name = session_->GetOutputNameAllocated(0,allocator);
      const char* input_names[] = {in.name.c_str()};
      const char* output_names[] = {output_name.get()};
      auto values = session_->Run(Ort::RunOptions{nullptr},input_names,&value,1,output_names,1);
      auto info = values.front().GetTensorTypeAndShapeInfo();
      if (info.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) return Output::failure("Expected float32 output");
      lingtouch::Tensor out;
      out.name = output_name.get();
      out.shape = info.GetShape();
      out.data.resize(info.GetElementCount()*sizeof(float));
      std::memcpy(out.data.data(),values.front().GetTensorData<float>(),out.data.size());
      return Output::success({std::move(out)});
    } catch (const std::exception& e) { return Output::failure(e.what()); }
  }

 private:
  Specs specs(bool input) const {
    if (!session_) return Specs::failure("ONNX model is not loaded");
    try {
      Ort::AllocatorWithDefaultOptions allocator;
      std::vector<lingtouch::TensorSpec> values;
      const auto count=input ? session_->GetInputCount() : session_->GetOutputCount();
      for (size_t i=0; i<count; ++i) {
        auto type=input ? session_->GetInputTypeInfo(i) : session_->GetOutputTypeInfo(i);
        auto info=type.GetTensorTypeAndShapeInfo();
        if (info.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) return Specs::failure("Expected float32 spec");
        auto name=input ? session_->GetInputNameAllocated(i,allocator) : session_->GetOutputNameAllocated(i,allocator);
        values.push_back({name.get(),lingtouch::TensorType::kFloat32,info.GetShape()});
      }
      return Specs::success(std::move(values));
    } catch (const std::exception& e) { return Specs::failure(e.what()); }
  }
  std::unique_ptr<Ort::Session> session_;
};
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_lingtouch_companion_OcrRuntime_openReader(JNIEnv* env, jobject, jstring path) {
  const char* name = env->GetStringUTFChars(path,nullptr);
  if (!name) return 0;
  jlong handle=0;
  try {
    auto reader=lingtouch::make_text_reader([] { return std::make_unique<OrtReaderBackend>(); });
    const auto status=reader->load(name);
    if (!status) throw std::runtime_error(status.message);
    handle=reinterpret_cast<jlong>(reader.release());
  } catch (const std::exception& e) { fail(env,e); }
  env->ReleaseStringUTFChars(path,name);
  return handle;
}

extern "C" JNIEXPORT void JNICALL
Java_com_lingtouch_companion_OcrRuntime_closeReader(JNIEnv*, jobject, jlong handle) {
  delete reinterpret_cast<lingtouch::TextReader*>(handle);
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_lingtouch_companion_OcrRuntime_readImage(JNIEnv* env, jobject, jlong handle,
                                               jbyteArray rgba, jint width, jint height) {
  try {
    lingtouch::RgbaImage image{width,height,{}};
    image.data.resize(env->GetArrayLength(rgba));
    env->GetByteArrayRegion(rgba,0,image.data.size(),reinterpret_cast<jbyte*>(image.data.data()));
    if (env->ExceptionCheck()) return nullptr;
    auto result=reinterpret_cast<lingtouch::TextReader*>(handle)->read(image);
    if (!result) throw std::runtime_error(result.error());
    std::string text;
    for (const auto& line : result.value()) {
      if (!text.empty()) text+='\n';
      text+=line.text;
    }
    auto bytes=env->NewByteArray(text.size());
    if (bytes) env->SetByteArrayRegion(bytes,0,text.size(),reinterpret_cast<const jbyte*>(text.data()));
    return bytes;
  } catch (const std::exception& e) { fail(env,e); return nullptr; }
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_lingtouch_companion_VisionSession_open(JNIEnv* env, jobject, jstring path, jint threads) {
  const char* name = env->GetStringUTFChars(path, nullptr);
  if (!name) return 0;
  jlong handle = 0;
  try {
    Ort::SessionOptions opts;
    if (threads > 0) opts.SetIntraOpNumThreads(threads);
    handle = reinterpret_cast<jlong>(new Ort::Session(environment(), name, opts));
  } catch (const std::exception& e) { fail(env, e); }
  env->ReleaseStringUTFChars(path, name);
  return handle;
}

extern "C" JNIEXPORT void JNICALL
Java_com_lingtouch_companion_VisionSession_release(JNIEnv*, jobject, jlong handle) {
  delete reinterpret_cast<Ort::Session*>(handle);
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_lingtouch_companion_VisionSession_describe(JNIEnv* env, jobject, jlong handle, jboolean input) {
  try {
    auto& session = *reinterpret_cast<Ort::Session*>(handle);
    const auto count = input ? session.GetInputCount() : session.GetOutputCount();
    auto result = env->NewObjectArray(count * 2, env->FindClass("java/lang/Object"), nullptr);
    if (!result) return nullptr;
    Ort::AllocatorWithDefaultOptions allocator;
    for (size_t i = 0; i < count; ++i) {
      auto type = input ? session.GetInputTypeInfo(i) : session.GetOutputTypeInfo(i);
      auto tensor = type.GetTensorTypeAndShapeInfo();
      if (tensor.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
        throw std::runtime_error("Expected float32 tensor metadata");
      const auto dims = tensor.GetShape();
      auto name = input ? session.GetInputNameAllocated(i, allocator) : session.GetOutputNameAllocated(i, allocator);
      auto label = env->NewStringUTF(name.get());
      auto shape = env->NewLongArray(dims.size());
      if (!label || !shape) return nullptr;
      env->SetLongArrayRegion(shape, 0, dims.size(), dims.data());
      env->SetObjectArrayElement(result, i * 2, label);
      env->SetObjectArrayElement(result, i * 2 + 1, shape);
      env->DeleteLocalRef(label);
      env->DeleteLocalRef(shape);
      if (env->ExceptionCheck()) return nullptr;
    }
    return result;
  } catch (const std::exception& e) { fail(env, e); return nullptr; }
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_com_lingtouch_companion_VisionSession_infer(JNIEnv* env, jobject, jlong handle,
                                                jfloatArray input, jlongArray dims) {
  try {
    auto& session = *reinterpret_cast<Ort::Session*>(handle);
    std::vector<float> data(env->GetArrayLength(input));
    std::vector<int64_t> shape(env->GetArrayLength(dims));
    env->GetFloatArrayRegion(input, 0, data.size(), data.data());
    env->GetLongArrayRegion(dims, 0, shape.size(), shape.data());
    if (env->ExceptionCheck()) return nullptr;
    auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    auto tensor = Ort::Value::CreateTensor<float>(mem, data.data(), data.size(), shape.data(), shape.size());
    Ort::AllocatorWithDefaultOptions allocator;
    auto in = session.GetInputNameAllocated(0, allocator);
    auto out = session.GetOutputNameAllocated(0, allocator);
    const char* inputs[] = {in.get()};
    const char* outputs[] = {out.get()};
    auto values = session.Run(Ort::RunOptions{nullptr}, inputs, &tensor, 1, outputs, 1);
    auto info = values.front().GetTensorTypeAndShapeInfo();
    auto sizes = info.GetShape();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
        info.GetElementCount() > std::numeric_limits<jsize>::max())
      throw std::runtime_error("Expected float32 model output");
    auto result = env->NewObjectArray(2, env->FindClass("java/lang/Object"), nullptr);
    if (!result) return nullptr;
    auto size = env->NewLongArray(sizes.size());
    if (!size) return nullptr;
    auto dataOut = env->NewFloatArray(info.GetElementCount());
    if (!dataOut) return nullptr;
    env->SetLongArrayRegion(size, 0, sizes.size(), sizes.data());
    env->SetFloatArrayRegion(dataOut, 0, info.GetElementCount(), values.front().GetTensorData<float>());
    env->SetObjectArrayElement(result, 0, size);
    env->SetObjectArrayElement(result, 1, dataOut);
    return result;
  } catch (const std::exception& e) { fail(env, e); return nullptr; }
}
