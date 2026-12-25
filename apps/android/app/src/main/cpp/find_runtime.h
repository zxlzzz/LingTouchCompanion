#pragma once

#include <jni.h>
#include <utility>

#include "lingtouch/inference.h"

namespace lingtouch::android_find {

// FindView invokes the backend synchronously on the Java-owned camera worker.
// The runtime object is borrowed only for the duration of that JNI call.
struct Context {
  JNIEnv* env = nullptr;
  jobject runtime = nullptr;
  jmethodID load = nullptr;
  jmethodID predict = nullptr;
  jmethodID specs = nullptr;
  jmethodID close = nullptr;
};

inline bool failed(JNIEnv* env) {
  if (!env->ExceptionCheck()) return false;
  env->ExceptionClear();
  return true;
}

class Backend final : public InferenceBackend {
 public:
  explicit Backend(Context& context) : context_(context) {}
  ~Backend() override {
    if (loaded_ && context_.env) {
      context_.env->CallVoidMethod(context_.runtime, context_.close);
      failed(context_.env);
    }
  }

  std::string name() const override { return "onnx-runtime"; }

  Status load(const std::string& path, const InferenceOptions& options) override {
    auto* env = context_.env;
    auto file = env->NewStringUTF(path.c_str());
    if (!file) return Status::failure("Cannot allocate ONNX path");
    env->CallVoidMethod(context_.runtime, context_.load, file, jint(options.threads));
    env->DeleteLocalRef(file);
    if (failed(env)) return Status::failure("ONNX Runtime could not load " + path);
    loaded_ = true;
    return Status::success();
  }

  Result<std::vector<TensorSpec>> input_specs() const override { return query_specs(true); }
  Result<std::vector<TensorSpec>> output_specs() const override { return query_specs(false); }

  Result<std::vector<Tensor>> run(const std::vector<Tensor>& inputs) override {
    using Output = Result<std::vector<Tensor>>;
    if (inputs.size()!=1 || inputs.front().type!=TensorType::kFloat32)
      return Output::failure("Expected one float32 ONNX input");
    auto* env = context_.env;
    if (env->PushLocalFrame(8) != JNI_OK) {
      failed(env);
      return Output::failure("Cannot allocate JNI frame");
    }
    const auto result = predict(inputs.front());
    env->PopLocalFrame(nullptr);
    return result;
  }

 private:
  Result<std::vector<TensorSpec>> query_specs(bool input) const {
    using Specs = Result<std::vector<TensorSpec>>;
    auto* env = context_.env;
    if (!loaded_ || !env || env->PushLocalFrame(8) != JNI_OK) {
      if (env) failed(env);
      return Specs::failure("ONNX tensor metadata unavailable");
    }
    auto read = [&]() -> Specs {
      auto values = static_cast<jobjectArray>(env->CallObjectMethod(context_.runtime, context_.specs, jboolean(input)));
      if (failed(env) || !values) return Specs::failure("Cannot query ONNX tensor metadata");
      std::vector<TensorSpec> result;
      const auto count = env->GetArrayLength(values);
      for (jsize i = 0; i + 1 < count; i += 2) {
        auto label = static_cast<jstring>(env->GetObjectArrayElement(values, i));
        auto shape = static_cast<jlongArray>(env->GetObjectArrayElement(values, i + 1));
        if (failed(env) || !label || !shape) return Specs::failure("Incomplete ONNX tensor metadata");
        const char* name = env->GetStringUTFChars(label, nullptr);
        if (!name) return Specs::failure("Cannot read ONNX tensor name");
        TensorSpec spec;
        spec.name = name;
        env->ReleaseStringUTFChars(label, name);
        std::vector<jlong> dims(env->GetArrayLength(shape));
        env->GetLongArrayRegion(shape, 0, dims.size(), dims.data());
        env->DeleteLocalRef(label);
        env->DeleteLocalRef(shape);
        if (failed(env)) return Specs::failure("Cannot read ONNX tensor shape");
        spec.shape.assign(dims.begin(), dims.end());
        result.push_back(std::move(spec));
      }
      return Specs::success(std::move(result));
    };
    auto result = read();
    failed(env);
    env->PopLocalFrame(nullptr);
    return result;
  }
  Result<std::vector<Tensor>> predict(const Tensor& input) {
    using Output = Result<std::vector<Tensor>>;
    auto* env = context_.env;
    auto bytes = env->NewByteArray(jsize(input.data.size()));
    auto shape = env->NewLongArray(jsize(input.shape.size()));
    if (failed(env) || !bytes || !shape) return Output::failure("Cannot allocate ONNX tensors");
    std::vector<jlong> dimensions(input.shape.begin(),input.shape.end());
    env->SetByteArrayRegion(bytes,0,jsize(input.data.size()),reinterpret_cast<const jbyte*>(input.data.data()));
    env->SetLongArrayRegion(shape,0,jsize(dimensions.size()),dimensions.data());
    auto result = static_cast<jobjectArray>(
        env->CallObjectMethod(context_.runtime,context_.predict,bytes,shape));
    if (failed(env) || !result || env->GetArrayLength(result)!=2)
      return Output::failure("ONNX Runtime prediction failed");
    auto output_shape = static_cast<jlongArray>(env->GetObjectArrayElement(result,0));
    auto output_bytes = static_cast<jbyteArray>(env->GetObjectArrayElement(result,1));
    if (failed(env) || !output_shape || !output_bytes)
      return Output::failure("ONNX Runtime returned incomplete tensors");
    dimensions.resize(env->GetArrayLength(output_shape));
    env->GetLongArrayRegion(output_shape,0,jsize(dimensions.size()),dimensions.data());
    Tensor output;
    output.shape.assign(dimensions.begin(),dimensions.end());
    output.data.resize(env->GetArrayLength(output_bytes));
    env->GetByteArrayRegion(output_bytes,0,jsize(output.data.size()),reinterpret_cast<jbyte*>(output.data.data()));
    if (failed(env)) return Output::failure("Cannot read ONNX output");
    return Output::success({std::move(output)});
  }

  Context& context_;
  bool loaded_ = false;
};

}  // namespace lingtouch::android_find
