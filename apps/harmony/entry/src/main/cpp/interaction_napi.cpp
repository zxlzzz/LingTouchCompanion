#include "interaction_napi.h"
#include "napi_bytes.h"
#include <cstring>
#include <atomic>
#include <exception>
#include <string>
#include <vector>

namespace {
using lingtouch::agent::Interaction;
struct Context {
  std::function<std::shared_ptr<Interaction>()> interaction;
  std::function<std::shared_ptr<lingtouch::Engine>()> engine;
  std::shared_ptr<std::atomic<bool>> busy=std::make_shared<std::atomic<bool>>(false);
};
napi_value string(napi_env e,const std::string& s){napi_value v;napi_create_string_utf8(e,s.c_str(),s.size(),&v);return v;}
napi_value empty(napi_env e){napi_value v;napi_get_undefined(e,&v);return v;}
bool text_arg(napi_env e,napi_value value,std::string& s) {
  size_t n=0;if(napi_get_value_string_utf8(e,value,nullptr,0,&n)!=napi_ok || n>8192)return false;
  std::vector<char> bytes(n+1);if(napi_get_value_string_utf8(e,value,bytes.data(),bytes.size(),&n)!=napi_ok)return false;
  s.assign(bytes.data(),n);return true;
}
Context* args(napi_env e,napi_callback_info info,size_t count,napi_value* values) {
  void* data=nullptr;size_t n=count;
  if(napi_get_cb_info(e,info,&n,values,nullptr,&data)!=napi_ok || n<count || !data) {
    napi_throw_type_error(e,nullptr,"交互接口参数不正确");return nullptr;
  }
  return static_cast<Context*>(data);
}
std::shared_ptr<Interaction> ready(napi_env e,Context* c) {
  auto runtime=c?c->interaction():nullptr;
  if(!runtime)napi_throw_error(e,nullptr,"交互核心尚未初始化");
  return runtime;
}
napi_value state(napi_env e,napi_callback_info i) {
  auto* c=args(e,i,0,nullptr);auto runtime=ready(e,c);if(!runtime)return nullptr;
  const auto engine=c->engine();if(engine)runtime->update(engine->latest_grid());
  return string(e,runtime->state_json());
}
napi_value submit(napi_env e,napi_callback_info i) {
  napi_value value[1];auto* c=args(e,i,1,value);auto runtime=ready(e,c);if(!runtime)return nullptr;
  std::string text;if(!text_arg(e,value[0],text)){napi_throw_type_error(e,nullptr,"指令必须是有限长度的文字");return nullptr;}
  return string(e,runtime->text(text).message);
}
napi_value button(napi_env e,napi_callback_info i) {
  auto runtime=ready(e,args(e,i,0,nullptr));if(!runtime)return nullptr;runtime->button();return empty(e);
}
napi_value begin(napi_env e,napi_callback_info i) {
  napi_value value;size_t count=1;void* data=nullptr;
  if(napi_get_cb_info(e,i,&count,&value,nullptr,&data)!=napi_ok || !data)return nullptr;
  auto runtime=ready(e,static_cast<Context*>(data));if(!runtime)return nullptr;
  std::string mode="command";
  if(count && (!text_arg(e,value,mode) || (mode!="command" && mode!="wake"))) {
    napi_throw_type_error(e,nullptr,"收音模式必须为command或wake");return nullptr;
  }
  return string(e,runtime->begin_listening(mode=="wake").message);
}
napi_value cancel(napi_env e,napi_callback_info i) {
  auto runtime=ready(e,args(e,i,0,nullptr));if(!runtime)return nullptr;runtime->cancel_listening();return empty(e);
}
struct Work {
  napi_async_work work=nullptr;napi_deferred deferred=nullptr;
  std::shared_ptr<Interaction> runtime;
  std::string operation,text,error;
  std::vector<int16_t> pcm;
  std::vector<uint8_t> audio;
  std::shared_ptr<std::atomic<bool>> busy;
  ~Work(){if(busy)busy->store(false);}
};
void execute(napi_env,void* data) {
  auto& job=*static_cast<Work*>(data);
  try {
  if(job.operation=="load")job.error=job.runtime->load_speech(job.text).message;
  else if(job.operation=="accept") {auto r=job.runtime->audio(job.pcm.data(),job.pcm.size());if(!r)job.error=r.error();}
  else if(job.operation=="finish") {auto r=job.runtime->finish_listening();if(!r)job.error=r.error();}
  else {auto r=job.runtime->speak(job.text);if(r)job.audio=std::move(r.value());else job.error=r.error();}
  } catch(const std::exception& e){job.error=std::string("语音任务失败：")+e.what();}
}
void complete(napi_env e,napi_status status,void* data) {
  std::unique_ptr<Work> job(static_cast<Work*>(data));
  if(!e)return;
  if(status!=napi_ok)job->error="语音任务已取消";
  napi_value result;napi_create_object(e,&result);napi_set_named_property(e,result,"error",string(e,job->error));
  if(!job->audio.empty()) {
    void* bytes=nullptr;napi_value value;
    if(napi_create_arraybuffer(e,job->audio.size(),&bytes,&value)==napi_ok) {
      std::memcpy(bytes,job->audio.data(),job->audio.size());napi_set_named_property(e,result,"audio",value);
    } else napi_set_named_property(e,result,"error",string(e,"无法分配播报缓冲"));
  }
  napi_resolve_deferred(e,job->deferred,result);napi_delete_async_work(e,job->work);
}
napi_value task(napi_env e,napi_callback_info i) {
  napi_value values[3];auto* c=args(e,i,3,values);auto runtime=ready(e,c);if(!runtime)return nullptr;
  bool expected=false;
  if(!c->busy->compare_exchange_strong(expected,true)) {
    napi_throw_error(e,nullptr,"语音仍在处理上一项操作");return nullptr;
  }
  auto job=std::make_unique<Work>();job->runtime=std::move(runtime);
  job->busy=c->busy;
  if(!text_arg(e,values[0],job->operation)||!text_arg(e,values[1],job->text) ||
      (job->operation!="load"&&job->operation!="accept"&&job->operation!="finish"&&job->operation!="synthesize")) {
    napi_throw_type_error(e,nullptr,"不支持的语音操作");return nullptr;
  }
  const uint8_t* bytes=nullptr;size_t n=0;
  if(!lingtouch_napi_bytes(e,values[2],&bytes,&n) || n>64000 || n%2) {
    napi_throw_type_error(e,nullptr,"录音数据长度无效");return nullptr;
  }
  job->pcm.resize(n/2);for(size_t k=0;k<n/2;++k)job->pcm[k]=static_cast<int16_t>(bytes[2*k]|uint16_t(bytes[2*k+1])<<8);
  napi_value promise;napi_create_promise(e,&job->deferred,&promise);
  if(napi_create_async_work(e,nullptr,string(e,"LingTouch offline speech"),execute,complete,job.get(),&job->work)!=napi_ok) {
    napi_reject_deferred(e,job->deferred,string(e,"无法创建语音任务"));return promise;
  }
  if(napi_queue_async_work(e,job->work)!=napi_ok) {
    napi_delete_async_work(e,job->work);napi_reject_deferred(e,job->deferred,string(e,"无法排队语音任务"));return promise;
  }
  job.release();return promise;
}
}
void register_interaction_api(napi_env env,napi_value exports,
  std::function<std::shared_ptr<Interaction>()> interaction,
  std::function<std::shared_ptr<lingtouch::Engine>()> engine) {
  auto* c=new Context{std::move(interaction),std::move(engine)};
  if(napi_add_env_cleanup_hook(env,[](void* p){delete static_cast<Context*>(p);},c)!=napi_ok){delete c;return;}
  napi_property_descriptor properties[]={
    {"interactionState",nullptr,state,nullptr,nullptr,nullptr,napi_default,c},
    {"submitText",nullptr,submit,nullptr,nullptr,nullptr,napi_default,c},
    {"handleButton",nullptr,button,nullptr,nullptr,nullptr,napi_default,c},
    {"voiceBegin",nullptr,begin,nullptr,nullptr,nullptr,napi_default,c},
    {"voiceCancel",nullptr,cancel,nullptr,nullptr,nullptr,napi_default,c},
    {"voiceTask",nullptr,task,nullptr,nullptr,nullptr,napi_default,c},
  };
  napi_define_properties(env,exports,sizeof(properties)/sizeof(properties[0]),properties);
}
