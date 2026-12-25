#include "napi/native_api.h"
#include "lingtouch/inference.h"
#include <cstring>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include "edge_backend.h"
#include <memory>
#include <mutex>
#ifdef EDGE_HOST_TEST
#include "include/c_api/model_c.h"
#define API(x) MS##x
#define CPU kMSDeviceTypeCPU
#define FP32 kMSDataTypeNumberTypeFloat32
#define MINDIR kMSModelTypeMindIR
#else
#include <mindspore/model.h>
#define API(x) OH_AI_##x
#define CPU OH_AI_DEVICETYPE_CPU
#define FP32 OH_AI_DATATYPE_NUMBERTYPE_FLOAT32
#define MINDIR OH_AI_MODELTYPE_MINDIR
#endif

namespace {
using namespace lingtouch;
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point start) {
  return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}
// Called on the async worker. Some devices restrict procfs access.
double processPssKiB() {
  std::ifstream input("/proc/self/smaps_rollup");
  std::string line;
  while (std::getline(input,line)) {
    double value = 0;
    if (std::sscanf(line.c_str(),"Pss: %lf",&value)==1) return value;
  }
  return -1;
}
using Batch = std::vector<Tensor>;
using Prediction = Result<Batch>;
struct Spec {
  const char* file;
  std::vector<int64_t> input, output;
};
const Spec specs[] = {
  {"coco.ms",{1,480,640,3},{1,84,6300}},
  {"world14.ms",{1,3,640,640},{1,18,8400}},
  {"det.ms",{1,3,640,640},{1,1,640,640}},
  {"fixed.ms",{1,3,48,320},{1,40,6906}},
  {"world14m.ms",{1,3,640,640},{1,18,8400}}
};

bool matches(API(TensorHandle) t, const std::vector<int64_t>& dims) {
  size_t rank = 0;
  const auto* p = API(TensorGetShape)(t,&rank);
  size_t bytes = sizeof(float);
  for (auto d : dims) bytes *= d;
  return p && rank == dims.size() && std::equal(dims.begin(),dims.end(),p)
    && API(TensorGetDataType)(t) == FP32 && API(TensorGetDataSize)(t) == bytes;
}

// One job owns the rawfile and model for the entire batch of text crops.
class Lite final : public InferenceBackend {
 public:
  Lite() = default;
  Lite(const Spec& s, const std::vector<uint8_t>& raw) : spec(&s), rawfile(&raw) {}
  ~Lite() override {
    if (model) API(ModelDestroy)(&model);
    if (context) API(ContextDestroy)(&context);
  }
  std::string name() const override { return "mindspore-lite"; }
  Status load(const std::string& path, const InferenceOptions& opts) override {
    if (model) return Status::failure("model already initialized");
    if (rawfile) {
      if (path != spec->file || rawfile->empty()) return Status::failure("invalid rawfile model");
    } else {
      const std::filesystem::path file(path);
      if (!file.is_absolute()) return Status::failure("expected absolute model path");
      const auto name = file.filename().string();
      const auto entry = std::find_if(std::begin(specs), std::end(specs),
                                     [&](const Spec& candidate) { return name == candidate.file; });
      if (entry == std::end(specs)) return Status::failure("unsupported Lite model: " + name);
      std::ifstream source(file, std::ios::binary | std::ios::ate);
      const auto size = source.tellg();
      if (size <= 0 || size > 64 * 1024 * 1024) return Status::failure("invalid model file: " + path);
      file_bytes.resize(static_cast<size_t>(size));
      source.seekg(0);
      if (!source.read(reinterpret_cast<char*>(file_bytes.data()), size)) {
        return Status::failure("cannot read model file: " + path);
      }
      spec = entry;
    }
    const auto& bytes = rawfile ? *rawfile : file_bytes;
    context = API(ContextCreate)();
    model = API(ModelCreate)();
    if (!model || !context) return Status::failure("Lite init");
    auto cpu = API(DeviceInfoCreate)(CPU);
    if (!cpu) return Status::failure("Lite CPU");
    API(ContextSetThreadNum)(context,opts.threads > 0 ? opts.threads : 2);
    API(ContextAddDeviceInfo)(context,cpu);
    auto rc = API(ModelBuild)(model,bytes.data(),bytes.size(),MINDIR,context);
    context = nullptr;  // ModelBuild takes ownership of the Lite context.
    if (rc != 0) return Status::failure(path+" build "+std::to_string(rc));
    ready = true;
    return Status::success();
  }
  double predictMs = 0;
  Result<std::vector<TensorSpec>> input_specs() const override { return query_specs(true); }
  Result<std::vector<TensorSpec>> output_specs() const override { return query_specs(false); }

  Result<std::vector<TensorSpec>> query_specs(bool input) const {
    using Specs = Result<std::vector<TensorSpec>>;
    if (!ready) return Specs::failure("Lite model is not loaded");
    const auto tensors = input ? API(ModelGetInputs)(model) : API(ModelGetOutputs)(model);
    std::vector<TensorSpec> result;
    for (size_t i = 0; i < tensors.handle_num; ++i) {
      const auto tensor = tensors.handle_list[i];
      if (API(TensorGetDataType)(tensor) != FP32) return Specs::failure("Unsupported Lite tensor type");
      size_t rank = 0;
      const auto* dims = API(TensorGetShape)(tensor, &rank);
      TensorSpec value;
      if (const auto* name = API(TensorGetName)(tensor)) value.name = name;
      if (rank && !dims) return Specs::failure("Missing Lite tensor shape");
      if (rank) value.shape.assign(dims, dims + rank);
      result.push_back(std::move(value));
    }
    return Specs::success(std::move(result));
  }
  Prediction run(const Batch& inputs) override {
    if (!ready) return Prediction::failure("Lite model is not loaded");
    auto in = API(ModelGetInputs)(model);
    if (inputs.size()!=1 || in.handle_num!=1 || !matches(in.handle_list[0],spec->input)
        || inputs[0].shape!=spec->input || inputs[0].type!=TensorType::kFloat32
        || inputs[0].data.size()!=API(TensorGetDataSize)(in.handle_list[0]))
      return Prediction::failure("input mismatch");
    auto dst = API(TensorGetMutableData)(in.handle_list[0]);
    if (!dst) return Prediction::failure("input allocation");
    std::memcpy(dst,inputs[0].data.data(),inputs[0].data.size());
    auto out = API(ModelGetOutputs)(model);
    const auto start = Clock::now();
    const auto status = API(ModelPredict)(model,in,&out,nullptr,nullptr);
    predictMs = elapsed(start);
    if (status!=0 || out.handle_num!=1
        || !matches(out.handle_list[0],spec->output)) return Prediction::failure("prediction or output shape");
    auto t = out.handle_list[0];
    auto data = static_cast<const uint8_t*>(API(TensorGetData)(t));
    if (!data) return Prediction::failure("empty output");
    Batch result(1);
    result[0].shape=spec->output;
    result[0].name=API(TensorGetName)(t);
    result[0].data.assign(data,data+API(TensorGetDataSize)(t));
    return Prediction::success(std::move(result));
  }
 private:
  const Spec* spec = nullptr;
  const std::vector<uint8_t>* rawfile = nullptr;
  std::vector<uint8_t> file_bytes;
  bool ready = false;
  API(ModelHandle) model=nullptr;
  API(ContextHandle) context=nullptr;
};

// One slot per ArkTS environment. Jobs keep the slot alive until completion.
struct Detector {
  std::vector<uint8_t> weights;
  Lite backend;
  std::mutex lock;
  bool loaded=false;
  uint32_t id;
  Detector(uint32_t index,std::vector<uint8_t>& raw)
      :weights(std::move(raw)),backend(specs[index],weights),id(index){}
};
using Slot=std::shared_ptr<Detector>;
struct Job {
  Slot detector;
  napi_async_work work{};
  napi_deferred promise{};
  uint32_t id=0;
  uint32_t samples=0;
  double loadMs=0, pssKiB=-1;
  std::vector<double> times;
  std::vector<uint8_t> raw,input,output;
  std::string error;
};
void Execute(napi_env, void* ptr) {
  auto& j=*static_cast<Job*>(ptr);
  const auto& s=specs[j.id];
  if (!j.detector) j.detector=std::make_shared<Detector>(j.id,j.raw);
  auto& d=*j.detector;
  std::lock_guard<std::mutex> guard(d.lock);
  auto& backend=d.backend;
  if (!d.loaded) {
    const auto start = Clock::now();
    auto status=backend.load(s.file,{2,false});
    j.loadMs=elapsed(start);
    if (!status) { j.error=status.message; return; }
    d.loaded=true;
  }
  size_t step=sizeof(float);
  for (auto d:s.input) step*=d;
  if (j.input.empty() || j.input.size()%step || j.input.size()/step>(j.id==3?16u:1u)) {
    j.error="invalid batch"; return;
  }
  Batch batch(1);
  batch[0].shape=s.input;
  batch[0].name=j.id<2?"images":"x";
  if (j.samples) {
    batch[0].data.assign(j.input.begin(), j.input.begin() + step);
    for (uint32_t i = 0; i < j.samples + 3; ++i) {
      auto result = backend.run(batch);
      if (!result) { j.error = result.error(); return; }
      if (i >= 3) j.times.push_back(backend.predictMs);
    }
  }
  for (size_t offset=0;offset<j.input.size();offset+=step) {
    auto src=j.input.data()+offset;
    batch[0].data.assign(src,src+step);
    auto r=backend.run(batch);
    if (!r) { j.error=r.error(); return; }
    if (!j.samples) j.times.push_back(backend.predictMs);
    const auto& data=r.value()[0].data;
    j.output.insert(j.output.end(),data.begin(),data.end());
  }
  j.pssKiB=processPssKiB();
}
void Complete(napi_env env,napi_status status,void* ptr) {
  std::unique_ptr<Job> j(static_cast<Job*>(ptr));
  napi_value result;
  void* data=nullptr;
  if (status==napi_ok && j->error.empty() &&
      napi_create_arraybuffer(env,j->output.size(),&data,&result)==napi_ok) {
    std::memcpy(data,j->output.data(),j->output.size());
    napi_value response, times, value;
    napi_create_object(env,&response);
    napi_set_named_property(env,response,"data",result);
    napi_create_double(env,j->loadMs,&value);
    napi_set_named_property(env,response,"loadMs",value);
    napi_create_double(env,j->pssKiB,&value);
    napi_set_named_property(env,response,"pssKiB",value);
    napi_create_array_with_length(env,j->times.size(),&times);
    for (uint32_t i=0;i<j->times.size();++i) {
      napi_create_double(env,j->times[i],&value);
      napi_set_element(env,times,i,value);
    }
    napi_set_named_property(env,response,"predictMs",times);
    napi_resolve_deferred(env,j->promise,response);
  } else {
    if (j->error.empty()) j->error="Lite async failure";
    napi_value msg;
    napi_create_string_utf8(env,j->error.c_str(),NAPI_AUTO_LENGTH,&msg);
    napi_create_error(env,nullptr,msg,&result);
    napi_reject_deferred(env,j->promise,result);
  }
  napi_delete_async_work(env,j->work);
}
}
static napi_value queuePrediction(napi_env env,napi_callback_info info,bool stream) {
  void* data=nullptr;
  auto j=std::make_unique<Job>();
  napi_value args[4],promise,label;
  size_t count=4;
  bool ok=napi_get_cb_info(env,info,&count,args,nullptr,&data)==napi_ok && (count==3 || (!stream && count==4))
      && napi_get_value_uint32(env,args[0],&j->id)==napi_ok && j->id<5;
  if (ok && count == 4) {
    ok = napi_get_value_uint32(env,args[3],&j->samples)==napi_ok &&
         j->samples>=20 && j->samples<=100;
  }
  for (int i=1;ok && i<=2;++i) {
    void* buf=nullptr;
    size_t len=0;
    ok=napi_get_arraybuffer_info(env,args[i],&buf,&len)==napi_ok && buf && len && len<=64*1024*1024;
    if (stream && i==1 && len==0 && (j->id<2 || j->id==4) && data && *static_cast<Slot*>(data)) {
      j->detector=*static_cast<Slot*>(data);
      ok=j->detector->id==j->id;
      continue;
    }
    if (ok) {
      auto p=static_cast<uint8_t*>(buf);
      (i==1?j->raw:j->input).assign(p,p+len);
    }
  }
  if (stream && ok) {
    ok=data && (j->id<2 || j->id==4);
    if (ok && !j->detector) {
      j->detector=std::make_shared<Detector>(j->id,j->raw);
      *static_cast<Slot*>(data)=j->detector;
    }
  }
  if (!ok) { napi_throw_type_error(env,nullptr,"Invalid edge inputs"); return nullptr; }
  napi_create_string_utf8(env,"EdgeRun",NAPI_AUTO_LENGTH,&label);
  if (napi_create_promise(env,&j->promise,&promise)!=napi_ok ||
      napi_create_async_work(env,nullptr,label,Execute,Complete,j.get(),&j->work)!=napi_ok ||
      napi_queue_async_work(env,j->work)!=napi_ok) {
    if (j->work) napi_delete_async_work(env,j->work);
    napi_throw_error(env,nullptr,"Cannot queue inference"); return nullptr;
  }
  j.release();
  return promise;
}

std::unique_ptr<lingtouch::InferenceBackend> make_harmony_lite_backend() {
  return std::make_unique<Lite>();
}

napi_value EdgeRun(napi_env e,napi_callback_info i){return queuePrediction(e,i,false);}
static napi_value streamRun(napi_env e,napi_callback_info i){return queuePrediction(e,i,true);}
static napi_value streamRelease(napi_env e,napi_callback_info i){
  size_t n=0; void* data=nullptr; napi_value v;
  napi_get_cb_info(e,i,&n,nullptr,nullptr,&data);
  if(data)static_cast<Slot*>(data)->reset();
  napi_get_undefined(e,&v);return v;
}
void register_edge_stream(napi_env e,napi_value exports){
  auto slot=new Slot();
  if(napi_add_env_cleanup_hook(e,[](void* arg){delete static_cast<Slot*>(arg);},slot)!=napi_ok){
    delete slot; return;
  }
  napi_property_descriptor d[]={
    {"streamRun",nullptr,streamRun,nullptr,nullptr,nullptr,napi_default,slot},
    {"streamRelease",nullptr,streamRelease,nullptr,nullptr,nullptr,napi_default,slot}};
  napi_define_properties(e,exports,2,d);
}
