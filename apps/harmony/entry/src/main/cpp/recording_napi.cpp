#include "recording_napi.h"
#include "../../../../../common/debug_recording.h"

#include <atomic>
#include <exception>
#include <vector>

namespace {
using namespace lingtouch;
napi_value text(napi_env env, const std::string& value) {
  napi_value out; napi_create_string_utf8(env, value.data(), value.size(), &out); return out;
}
bool read_text(napi_env env, napi_value value, std::string& out) {
  size_t length = 0;
  if (napi_get_value_string_utf8(env,value,nullptr,0,&length)!=napi_ok || length>1024*1024) return false;
  std::vector<char> bytes(length+1);
  if (napi_get_value_string_utf8(env,value,bytes.data(),bytes.size(),&length)!=napi_ok) return false;
  out.assign(bytes.data(),length); return true;
}
struct Context {
  std::function<std::shared_ptr<Engine>()> engine;
  std::shared_ptr<DebugRecording> recording;
  ImuInput* imu;
  std::function<void()> invalidate;
  std::atomic<bool> busy{false};
};
using Handle = std::shared_ptr<Context>;
struct Work {
  Handle context;
  std::shared_ptr<Engine> engine;
  std::string operation, directory, note, error;
  napi_async_work work = nullptr;
  napi_deferred deferred = nullptr;
  ~Work() { if (context) context->busy = false; }
};
void execute(napi_env, void* data) {
  auto& job = *static_cast<Work*>(data);
  try {
    const auto result = job.operation == "start" ?
        job.context->recording->start(*job.engine,job.directory,job.note) :
        job.context->recording->stop(*job.context->imu);
    if (!result) job.error = result.message;
    else if (job.operation=="start" && job.context->invalidate) job.context->invalidate();
  } catch (const std::exception& error) { job.error = error.what(); }
}
void complete(napi_env env, napi_status status, void* data) {
  std::unique_ptr<Work> job(static_cast<Work*>(data));
  if (!env) return;
  if (status!=napi_ok) job->error="录制操作已取消";
  napi_resolve_deferred(env,job->deferred,text(env,job->error));
  napi_delete_async_work(env,job->work);
}
napi_value task(napi_env env, napi_callback_info info) {
  size_t count=3; napi_value args[3]; void* data=nullptr;
  if (napi_get_cb_info(env,info,&count,args,nullptr,&data)!=napi_ok || !data || count!=3) {
    napi_throw_type_error(env,nullptr,"录制操作需要 operation、directory、note"); return nullptr;
  }
  auto context=*static_cast<Handle*>(data);
  auto job=std::make_unique<Work>();
  if (!read_text(env,args[0],job->operation) || !read_text(env,args[1],job->directory) ||
      !read_text(env,args[2],job->note) || (job->operation!="start" && job->operation!="stop")) {
    napi_throw_type_error(env,nullptr,"录制操作参数无效"); return nullptr;
  }
  bool expected=false;
  if (!context->busy.compare_exchange_strong(expected,true)) {
    napi_throw_error(env,nullptr,"录制操作正在处理"); return nullptr;
  }
  job->context=context; job->engine=context->engine();
  if (!job->engine) { napi_throw_error(env,nullptr,"核心尚未初始化"); return nullptr; }
  napi_value promise; napi_create_promise(env,&job->deferred,&promise);
  if (napi_create_async_work(env,nullptr,text(env,"LingTouch recording"),execute,complete,job.get(),&job->work)!=napi_ok) {
    napi_reject_deferred(env,job->deferred,text(env,"无法创建录制任务")); return promise;
  }
  if (napi_queue_async_work(env,job->work)!=napi_ok) {
    napi_delete_async_work(env,job->work); napi_reject_deferred(env,job->deferred,text(env,"无法排队录制任务")); return promise;
  }
  job.release(); return promise;
}
napi_value stats(napi_env env, napi_callback_info info) {
  size_t count=0; void* data=nullptr;
  if (napi_get_cb_info(env,info,&count,nullptr,nullptr,&data)!=napi_ok || !data) return nullptr;
  return text(env,(*static_cast<Handle*>(data))->recording->stats_json());
}
}  // namespace

void register_recording_api(napi_env env, napi_value exports,
    std::function<std::shared_ptr<lingtouch::Engine>()> engine,
    std::shared_ptr<lingtouch::DebugRecording> recording, lingtouch::ImuInput* imu,
    std::function<void()> invalidate) {
  auto context=std::make_shared<Context>();
  context->engine=std::move(engine); context->recording=std::move(recording);
  context->imu=imu; context->invalidate=std::move(invalidate);
  auto* handle=new Handle(std::move(context));
  if (napi_add_env_cleanup_hook(env,[](void* value){delete static_cast<Handle*>(value);},handle)!=napi_ok) {
    delete handle; napi_throw_error(env,nullptr,"无法注册录制清理"); return;
  }
  napi_property_descriptor properties[]={
    {"recordingTask",nullptr,task,nullptr,nullptr,nullptr,napi_default,handle},
    {"recordingStats",nullptr,stats,nullptr,nullptr,nullptr,napi_default,handle}
  };
  napi_define_properties(env,exports,sizeof(properties)/sizeof(properties[0]),properties);
}
