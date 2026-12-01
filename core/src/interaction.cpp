#include "lingtouch/agent/interaction.h"
#include "lingtouch/agent/wake.h"
#include <utility>
#include <exception>

namespace lingtouch::agent {
namespace {
std::string quoted(const std::string& text) {
  std::string out="\"";
  for(unsigned char c:text) {
    if(c=='"' || c=='\\'){out+='\\';out+=static_cast<char>(c);}
    else if(c=='\n')out+="\\n";
    else if(c=='\r')out+="\\r";
    else if(c=='\t')out+="\\t";
    else if(c>=32)out+=static_cast<char>(c);
  }
  return out+'"';
}
void put32(std::vector<uint8_t>& out,size_t at,uint32_t n) {
  for(int i=0;i<4;++i)out[at+i]=static_cast<uint8_t>(n>>(8*i));
}
}
Interaction::Interaction(const Config& config):Interaction(config,make_speech_recognizer(),make_speech_synthesizer()) {}
Interaction::Interaction(const Config& config,std::unique_ptr<SpeechRecognizer> recognizer,
  std::unique_ptr<SpeechSynthesizer> synthesizer):config_(config),agent_(make_agent()),session_(make_session(config)),
  recognizer_(std::move(recognizer)),synthesizer_(std::move(synthesizer)) {
  agent_->load("");
  SessionCallbacks cb;
  cb.on_mode_changed=[this](ViewMode mode){std::lock_guard<std::recursive_mutex> lock(mutex_);state_.mode=mode;frame_.reset();state_.frame_available=false;++state_.revision;};
  cb.on_handle_frame=[this](const HandleFrame& frame){std::lock_guard<std::recursive_mutex> lock(mutex_);frame_=frame;state_.unavailable.clear();state_.frame_available=true;++state_.revision;};
  cb.on_handle_unavailable=[this](const std::string& why){std::lock_guard<std::recursive_mutex> lock(mutex_);frame_.reset();state_.frame_available=false;state_.unavailable=why;++state_.revision;};
  cb.on_announcement=[this](const Announcement& a){std::lock_guard<std::recursive_mutex> lock(mutex_);state_.announcement=a.text;++state_.announcement_id;};
  cb.on_find_target=[this](const std::string& target){std::lock_guard<std::recursive_mutex> lock(mutex_);state_.find_target=target;};
  cb.on_stair_alignment=[this](bool enabled){std::lock_guard<std::recursive_mutex> lock(mutex_);state_.align_stairs=enabled;};
  cb.on_help_request=[this]{std::lock_guard<std::recursive_mutex> lock(mutex_);++state_.help_request_id;};
  session_->start(std::move(cb));
}
Interaction::~Interaction(){session_->stop();}
Status Interaction::text(const std::string& text) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  state_.transcript=text;
  auto parsed=agent_->respond({text,{}});
  if(!parsed)return Status::failure(parsed.error());
  if(!parsed.value().speech.empty())session_->say(parsed.value().speech);
  for(const auto& command:parsed.value().commands)session_->submit(command);
  return Status::success();
}
void Interaction::button(){std::lock_guard<std::recursive_mutex> lock(mutex_);session_->submit({UserCommand::Kind::kHandleButton,{}});}
void Interaction::update(const OccupancyGrid& grid) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  if(grid.status==GridStatus::kNoFrame || grid.status==GridStatus::kNoCalibration) {
    if(last_frame_id_!=0){last_frame_id_=0;last_capture_ns_=0;session_->invalidate_perception();}
  } else if(grid.source_frame_id!=last_frame_id_ || grid.capture_time_ns!=last_capture_ns_) {
    last_frame_id_=grid.source_frame_id;last_capture_ns_=grid.capture_time_ns;session_->on_travel_grid(grid);
  }
  session_->tick();
}
void Interaction::height(const HeightGrid& g){std::lock_guard<std::recursive_mutex> lock(mutex_);session_->on_height_grid(g);}
void Interaction::find(const FindUpdate& g){std::lock_guard<std::recursive_mutex> lock(mutex_);session_->on_find_update(g);}
void Interaction::stairs(const SessionStairUpdate& g){std::lock_guard<std::recursive_mutex> lock(mutex_);session_->on_stairs(g);}
void Interaction::stairs(const StairUpdate& g){std::lock_guard<std::recursive_mutex> lock(mutex_);session_->on_stair_update(g);}
void Interaction::scene(const SessionSceneUpdate& g){std::lock_guard<std::recursive_mutex> lock(mutex_);session_->on_scene(g);}
void Interaction::hazard(const HazardAlert& g){std::lock_guard<std::recursive_mutex> lock(mutex_);session_->on_hazard(g);}
void Interaction::invalidate(){std::lock_guard<std::recursive_mutex> lock(mutex_);last_frame_id_=0;last_capture_ns_=0;session_->invalidate_perception();}
InteractionState Interaction::state(){std::lock_guard<std::recursive_mutex> lock(mutex_);session_->tick();return state_;}
std::string Interaction::state_json() {
  const auto s=state();
  return "{\"mode\":"+std::to_string(static_cast<int>(s.mode))+",\"revision\":"+std::to_string(s.revision)+
    ",\"announcementId\":"+std::to_string(s.announcement_id)+",\"announcement\":"+quoted(s.announcement)+
    ",\"unavailable\":"+quoted(s.unavailable)+",\"target\":"+quoted(s.find_target)+",\"transcript\":"+quoted(s.transcript)+
    ",\"frameAvailable\":"+(s.frame_available?"true":"false")+",\"speechReady\":"+(s.speech_ready?"true":"false")+
    ",\"listening\":"+(s.listening?"true":"false")+",\"alignStairs\":"+(s.align_stairs?"true":"false")+
    ",\"waitingForWake\":"+(s.waiting_for_wake?"true":"false")+",\"wakeId\":"+std::to_string(s.wake_id)+
    ",\"speechError\":"+quoted(s.speech_error)+",\"helpRequestId\":"+std::to_string(s.help_request_id)+"}";
}
Result<Pcb12Encoded> Interaction::encode(UnknownCellPolicy policy) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);session_->tick();
  if(!frame_)return Result<Pcb12Encoded>::failure(state_.unavailable.empty()?"当前模式尚无可发送画面":state_.unavailable);
  return encode_pcb12(*frame_,policy,config_.tactile.max_raised_dots);
}
Status Interaction::load_speech(const std::string& root) {
  std::lock_guard<std::mutex> speech(speech_mutex_);
  {std::lock_guard<std::recursive_mutex> lock(mutex_);state_.speech_ready=false;state_.listening=false;state_.waiting_for_wake=false;}
  Status status;
  try {status=recognizer_->load(root);if(status)status=synthesizer_->load(root);}
  catch(const std::exception& e){status=Status::failure(std::string("语音资源加载失败：")+e.what());}
  {std::lock_guard<std::recursive_mutex> lock(mutex_);state_.speech_ready=static_cast<bool>(status);state_.speech_error=status?"":status.message;}
  return status;
}
Status Interaction::begin_listening(bool wait_for_wake) {
  std::unique_lock<std::mutex> speech(speech_mutex_,std::try_to_lock);
  if(!speech.owns_lock())return Status::failure("语音正在处理上一项操作，请稍后重试");
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  if(!state_.speech_ready)return Status::failure(state_.speech_error.empty()?"离线语音尚未准备完成":state_.speech_error);
  try {recognizer_->reset();}
  catch(const std::exception& e){return Status::failure(std::string("无法开始收音：")+e.what());}
  state_.listening=true;state_.waiting_for_wake=wait_for_wake;state_.transcript.clear();
  wake_command_pending_=false;wake_wait_samples_=0;return Status::success();
}
Result<RecognitionResult> Interaction::finalize(Result<RecognitionResult> result) {
  std::lock_guard<std::recursive_mutex> lock(mutex_);
  if(!state_.listening)return Result<RecognitionResult>::success({"",false});
  if(!result){
    // Continuous wake monitoring must survive the per-utterance cap, without executing a truncated sentence.
    if(state_.waiting_for_wake && result.error()=="单次收音超过15秒，请分开说") {
      recognizer_->reset();return Result<RecognitionResult>::success({"",false});
    }
    state_.listening=false;state_.waiting_for_wake=false;return result;
  }
  const auto wake=result.value().is_final?wake_command(result.value().text):std::optional<std::string>();
  if(state_.waiting_for_wake || wake) {
    if(!result.value().is_final)return Result<RecognitionResult>::success({"",false});
    const auto& command=wake;
    recognizer_->next_utterance();
    if(!command)return Result<RecognitionResult>::success({"",false});
    state_.waiting_for_wake=false;++state_.wake_id;
    state_.transcript="灵触随行";
    if(command->empty()) {
      wake_command_pending_=true;wake_wait_samples_=0;
      return Result<RecognitionResult>::success({"灵触随行",false});
    }
    result=Result<RecognitionResult>::success({*command,true});
  }
  if(wake_command_pending_) {
    if(!result.value().text.empty())wake_command_pending_=false;
    else if(result.value().is_final){recognizer_->next_utterance();return Result<RecognitionResult>::success({"",false});}
  }
  state_.transcript=result.value().text;
  if(result.value().is_final) {
    state_.listening=false;
    if(result.value().text.empty())session_->say("没有听清，请再说一次");
    else {const auto status=text(result.value().text);if(!status)return Result<RecognitionResult>::failure(status.message);}
  }
  return result;
}
Result<RecognitionResult> Interaction::audio(const int16_t* pcm,size_t size) {
  std::lock_guard<std::mutex> speech(speech_mutex_);
  {std::lock_guard<std::recursive_mutex> lock(mutex_);if(!state_.listening)return Result<RecognitionResult>::success({"",false});
    if(wake_command_pending_ && (wake_wait_samples_+=size)>128000){state_.listening=false;return Result<RecognitionResult>::success({"",false});}}
  try {return finalize(recognizer_->accept(pcm,size,AudioFormat{}));}
  catch(const std::exception& e){return finalize(Result<RecognitionResult>::failure(std::string("语音识别失败：")+e.what()));}
}
Result<RecognitionResult> Interaction::finish_listening() {
  std::lock_guard<std::mutex> speech(speech_mutex_);
  {std::lock_guard<std::recursive_mutex> lock(mutex_);if(!state_.listening)return Result<RecognitionResult>::success({"",false});}
  try {auto result=finalize(recognizer_->finish());
    std::lock_guard<std::recursive_mutex> lock(mutex_);state_.listening=false;state_.waiting_for_wake=false;return result;}
  catch(const std::exception& e){return finalize(Result<RecognitionResult>::failure(std::string("语音识别失败：")+e.what()));}
}
void Interaction::cancel_listening(){std::lock_guard<std::recursive_mutex> lock(mutex_);state_.listening=false;state_.waiting_for_wake=false;}
Result<std::vector<uint8_t>> Interaction::speak(const std::string& text) {
  std::lock_guard<std::mutex> speech(speech_mutex_);AudioFormat format;
  try {
  auto pcm=synthesizer_->synthesize(text,1,&format);if(!pcm)return Result<std::vector<uint8_t>>::failure(pcm.error());
  const size_t n=pcm.value().size()*2;std::vector<uint8_t> wav(44+n,0);
  auto magic=[&](size_t at,const char* s){for(int i=0;i<4;++i)wav[at+i]=static_cast<uint8_t>(s[i]);};
  magic(0,"RIFF");put32(wav,4,static_cast<uint32_t>(36+n));magic(8,"WAVE");magic(12,"fmt ");put32(wav,16,16);
  wav[20]=1;wav[22]=1;put32(wav,24,format.sample_rate_hz);put32(wav,28,format.sample_rate_hz*2);wav[32]=2;wav[34]=16;
  magic(36,"data");put32(wav,40,static_cast<uint32_t>(n));
  for(size_t i=0;i<pcm.value().size();++i){const auto value=static_cast<uint16_t>(pcm.value()[i]);wav[44+2*i]=value&255;wav[45+2*i]=value>>8;}
  return Result<std::vector<uint8_t>>::success(std::move(wav));
  } catch(const std::exception& e){return Result<std::vector<uint8_t>>::failure(std::string("语音合成失败：")+e.what());}
}
}  // namespace lingtouch::agent
