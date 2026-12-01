#include "lingtouch/agent/speech.h"
#include "../third_party/sherpa-onnx/c-api.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace lingtouch::agent {
namespace {
using Settings=std::map<std::string,std::string>;
std::string trim(const std::string& s) {
  const auto first=s.find_first_not_of(" \t\r\n");
  return first==std::string::npos?std::string():s.substr(first,s.find_last_not_of(" \t\r\n")-first+1);
}
Result<Settings> read_settings(const std::string& root) {
  std::ifstream in(std::filesystem::u8path(root)/"speech.conf");
  if(!in)return Result<Settings>::failure("缺少离线语音资源 speech.conf，请先安装语音资源包");
  Settings result;std::string line;
  while(std::getline(in,line)) {
    line=trim(line.substr(0,line.find('#')));if(line.empty())continue;
    const auto equal=line.find('=');if(equal==std::string::npos)return Result<Settings>::failure("speech.conf 格式错误");
    const auto key=trim(line.substr(0,equal));auto value=trim(line.substr(equal+1));
    if(!result.emplace(key,value).second)return Result<Settings>::failure("speech.conf 重复参数："+key);
  }
  return Result<Settings>::success(std::move(result));
}
std::string path(const Settings& settings,const std::string& root,const char* key) {
  const auto it=settings.find(key);if(it==settings.end() || it->second.empty())return {};
  return (std::filesystem::u8path(root)/std::filesystem::u8path(it->second)).u8string();
}
bool exists(const std::string& value) {
  std::error_code error;
  return !value.empty() && std::filesystem::exists(std::filesystem::u8path(value),error) && !error;
}

struct Library {
#ifdef _WIN32
  HMODULE module=nullptr;
  HMODULE ort=nullptr;
#else
  void* module=nullptr;
#endif
#define FUNCTION(name) decltype(&SherpaOnnx##name) name=nullptr
  FUNCTION(GetVersionStr);
  FUNCTION(CreateOnlineRecognizer); FUNCTION(DestroyOnlineRecognizer);
  FUNCTION(CreateOnlineStream); FUNCTION(DestroyOnlineStream);
  FUNCTION(OnlineStreamAcceptWaveform); FUNCTION(OnlineStreamInputFinished);
  FUNCTION(IsOnlineStreamReady); FUNCTION(DecodeOnlineStream);
  FUNCTION(GetOnlineStreamResult); FUNCTION(DestroyOnlineRecognizerResult);
  FUNCTION(OnlineStreamIsEndpoint);
  FUNCTION(OnlineStreamReset);
  FUNCTION(CreateOfflineTts); FUNCTION(DestroyOfflineTts);
  FUNCTION(OfflineTtsGenerateWithConfig); FUNCTION(DestroyOfflineTtsGeneratedAudio);
#undef FUNCTION
  ~Library() {
#ifdef _WIN32
    if(module)FreeLibrary(module);
    if(ort)FreeLibrary(ort);
#else
    if(module)dlclose(module);
#endif
  }
  template<class F> bool bind(F& fn,const char* symbol) {
#ifdef _WIN32
    fn=reinterpret_cast<F>(GetProcAddress(module,symbol));
#else
    fn=reinterpret_cast<F>(dlsym(module,symbol));
#endif
    return fn!=nullptr;
  }
  Status open(const Settings& settings) {
    const auto it=settings.find("library");
#ifdef _WIN32
    const std::string name=it==settings.end()?"sherpa-onnx-c-api.dll":it->second;
    const auto private_ort=std::filesystem::u8path(name).parent_path()/"onnxruntime.dll";
    if(private_ort.is_absolute() && std::filesystem::exists(private_ort))
      ort=LoadLibraryExW(private_ort.c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
    module=LoadLibraryExW(std::filesystem::u8path(name).c_str(),nullptr,
      std::filesystem::u8path(name).is_absolute()?LOAD_WITH_ALTERED_SEARCH_PATH:0);
#else
    const std::string name=it==settings.end()?"libsherpa-onnx-c-api.so":it->second;
    module=dlopen(name.c_str(),RTLD_NOW|RTLD_LOCAL);
#endif
    if(!module) {
#ifdef _WIN32
      return Status::failure("无法加载离线语音库 sherpa-onnx，系统错误码："+std::to_string(GetLastError()));
#else
      const char* error=dlerror();
      return Status::failure(std::string("无法加载离线语音库 sherpa-onnx：")+(error?error:"未提供系统原因"));
#endif
    }
    if(!bind(GetVersionStr,"SherpaOnnxGetVersionStr") || std::string(GetVersionStr())!="2.0.3")
      return Status::failure("离线语音库版本不匹配，需要 sherpa-onnx 2.0.3");
#define BIND(name) if(!bind(name,"SherpaOnnx" #name))return Status::failure("语音库缺少接口 " #name)
    BIND(CreateOnlineRecognizer);BIND(DestroyOnlineRecognizer);BIND(CreateOnlineStream);BIND(DestroyOnlineStream);
    BIND(OnlineStreamAcceptWaveform);BIND(OnlineStreamInputFinished);BIND(IsOnlineStreamReady);BIND(DecodeOnlineStream);
    BIND(GetOnlineStreamResult);BIND(DestroyOnlineRecognizerResult);BIND(OnlineStreamIsEndpoint);
    BIND(OnlineStreamReset);
    BIND(CreateOfflineTts);BIND(DestroyOfflineTts);BIND(OfflineTtsGenerateWithConfig);BIND(DestroyOfflineTtsGeneratedAudio);
#undef BIND
    return Status::success();
  }
};

class Recognizer final : public SpeechRecognizer {
 public:
  ~Recognizer() override { clear(); }
  Status load(const std::string& root) override {
    std::lock_guard<std::mutex> lock(mutex_);clear();
    auto settings=read_settings(root);if(!settings)return Status::failure(settings.error());
    const std::string encoder=path(settings.value(),root,"asr.encoder"),decoder=path(settings.value(),root,"asr.decoder"),
      joiner=path(settings.value(),root,"asr.joiner"),tokens=path(settings.value(),root,"asr.tokens");
    const auto type=settings.value().find("asr.type");
    const bool ctc=type!=settings.value().end() && type->second=="ctc";
    const auto model_type_option=settings.value().find("asr.model_type");
    const std::string model_type=model_type_option==settings.value().end()?(ctc?"zipformer2_ctc":"zipformer"):model_type_option->second;
    if(!exists(encoder)||!exists(tokens)||(!ctc&&(!exists(decoder)||!exists(joiner))))return Status::failure("中文识别模型文件不完整");
    api_=std::make_unique<Library>();auto loaded=api_->open(settings.value());if(!loaded){clear();return loaded;}
    SherpaOnnxOnlineRecognizerConfig config{};
    config.feat_config.sample_rate=16000;config.feat_config.feature_dim=80;
    if(ctc)config.model_config.zipformer2_ctc.model=encoder.c_str();
    else {config.model_config.transducer.encoder=encoder.c_str();config.model_config.transducer.decoder=decoder.c_str();config.model_config.transducer.joiner=joiner.c_str();}
    config.model_config.tokens=tokens.c_str();
    config.model_config.num_threads=2;config.model_config.provider="cpu";config.model_config.model_type=model_type.c_str();
    const std::string hotwords="灵触随行\n出行图\n高度图\n对准楼梯\n不用对准了\n再说一遍\n";
    if(!ctc){config.model_config.modeling_unit="cjkchar";config.hotwords_buf=hotwords.data();config.hotwords_buf_size=static_cast<int32_t>(hotwords.size());config.hotwords_score=1.5f;}
    config.decoding_method=ctc?"greedy_search":"modified_beam_search";config.max_active_paths=4;config.enable_endpoint=1;
    // 单次最多15秒由 accept 拒绝；不把“达到时限”当成一句话完成并执行半句。
    config.rule1_min_trailing_silence=2.4f;config.rule2_min_trailing_silence=.8f;config.rule3_min_utterance_length=60;
    recognizer_=api_->CreateOnlineRecognizer(&config);
    if(!recognizer_){clear();return Status::failure("离线识别模型初始化失败");}
    stream_=api_->CreateOnlineStream(recognizer_);samples_=0;finished_=false;input_finished_=false;
    if(!stream_){clear();return Status::failure("无法创建离线识别会话");}
    return Status::success();
  }
  Result<RecognitionResult> accept(const int16_t* pcm,size_t size,const AudioFormat& format) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!stream_)return Result<RecognitionResult>::failure("离线语音识别尚未初始化");
    if(finished_)return Result<RecognitionResult>::failure("本次收音已结束，请重新开始");
    if(format.sample_rate_hz!=16000 || format.channels!=1 || size>32000 || (!pcm && size))
      return Result<RecognitionResult>::failure("录音必须为 16kHz 单声道 PCM，每批不超过两秒");
    if(samples_+size>240000){finished_=true;return Result<RecognitionResult>::failure("单次收音超过15秒，请分开说");}
    waveform_.resize(size);for(size_t i=0;i<size;++i)waveform_[i]=pcm[i]/32768.0f;
    if(size)api_->OnlineStreamAcceptWaveform(stream_,16000,waveform_.data(),static_cast<int32_t>(size));
    samples_+=size;decode();
    finished_=api_->OnlineStreamIsEndpoint(recognizer_,stream_)!=0;
    return result(finished_);
  }
  Result<RecognitionResult> finish() override {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!stream_)return Result<RecognitionResult>::failure("离线语音识别尚未初始化");
    if(!finished_) {
      waveform_.assign(16000,0);api_->OnlineStreamAcceptWaveform(stream_,16000,waveform_.data(),16000);
      api_->OnlineStreamInputFinished(stream_);input_finished_=true;decode();finished_=true;
    }
    return result(true);
  }
  void reset() override {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!recognizer_)return;
    if(stream_)api_->DestroyOnlineStream(stream_);
    stream_=api_->CreateOnlineStream(recognizer_);samples_=0;finished_=false;input_finished_=false;
  }
  void next_utterance() override {
    std::unique_lock<std::mutex> lock(mutex_);
    if(!stream_ || input_finished_){lock.unlock();reset();return;}
    api_->OnlineStreamReset(recognizer_,stream_);samples_=0;finished_=false;
  }
 private:
  void decode(){while(api_->IsOnlineStreamReady(recognizer_,stream_))api_->DecodeOnlineStream(recognizer_,stream_);}
  Result<RecognitionResult> result(bool final) {
    const auto* r=api_->GetOnlineStreamResult(recognizer_,stream_);
    if(!r)return Result<RecognitionResult>::failure("读取识别结果失败");
    RecognitionResult out{r->text?r->text:"",final};api_->DestroyOnlineRecognizerResult(r);
    return Result<RecognitionResult>::success(std::move(out));
  }
  void clear(){if(api_){if(stream_)api_->DestroyOnlineStream(stream_);if(recognizer_)api_->DestroyOnlineRecognizer(recognizer_);}
    stream_=nullptr;recognizer_=nullptr;api_.reset();samples_=0;finished_=false;}
  std::mutex mutex_;std::unique_ptr<Library> api_;
  const SherpaOnnxOnlineRecognizer* recognizer_=nullptr;const SherpaOnnxOnlineStream* stream_=nullptr;
  std::vector<float> waveform_;size_t samples_=0;bool finished_=false;bool input_finished_=false;
};

class Synthesizer final : public SpeechSynthesizer {
 public:
  ~Synthesizer() override { clear(); }
  Status load(const std::string& root) override {
    std::lock_guard<std::mutex> lock(mutex_);clear();
    auto settings=read_settings(root);if(!settings)return Status::failure(settings.error());
    const auto model=path(settings.value(),root,"tts.model"),tokens=path(settings.value(),root,"tts.tokens"),
      lexicon=path(settings.value(),root,"tts.lexicon"),dict=path(settings.value(),root,"tts.dict_dir"),data=path(settings.value(),root,"tts.data_dir");
    if(!exists(model)||!exists(tokens)||(!exists(lexicon)&&!exists(data)))return Status::failure("中文播报模型文件不完整");
    api_=std::make_unique<Library>();auto loaded=api_->open(settings.value());if(!loaded){clear();return loaded;}
    SherpaOnnxOfflineTtsConfig config{};
    config.model.vits.model=model.c_str();config.model.vits.tokens=tokens.c_str();config.model.vits.lexicon=lexicon.c_str();
    // 短设备提示使用低随机度，避免每次播报产生不同的时长/发音扰动。
    config.model.vits.dict_dir=dict.c_str();config.model.vits.data_dir=data.c_str();config.model.vits.noise_scale=.0001f;config.model.vits.noise_scale_w=.0001f;
    config.model.vits.length_scale=1;config.model.num_threads=2;config.model.provider="cpu";
    config.max_num_sentences=1;config.silence_scale=1;
    std::string rules;
    for(const auto* name:{"date.fst","number.fst","phone.fst"}) {
      const auto p=(std::filesystem::u8path(model).parent_path()/name).u8string();
      if(exists(p)){if(!rules.empty())rules+=",";rules+=p;}
    }
    config.rule_fsts=rules.c_str();tts_=api_->CreateOfflineTts(&config);
    if(!tts_){clear();return Status::failure("离线中文播报模型初始化失败");}
    return Status::success();
  }
  Result<std::vector<int16_t>> synthesize(const std::string& text,double speed,AudioFormat* format) override {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!tts_)return Result<std::vector<int16_t>>::failure("离线语音播报尚未初始化");
    if(!format || text.empty() || text.size()>1536 || !std::isfinite(speed) || speed<.5 || speed>2)
      return Result<std::vector<int16_t>>::failure("播报文本、语速或输出格式无效");
    SherpaOnnxGenerationConfig generation{};
    generation.speed=static_cast<float>(speed);generation.silence_scale=1;
    const auto* audio=api_->OfflineTtsGenerateWithConfig(tts_,text.c_str(),&generation,nullptr,nullptr);
    if(!audio)return Result<std::vector<int16_t>>::failure("离线语音合成失败");
    if(audio->n<=0 || !audio->samples || audio->sample_rate<8000 || audio->sample_rate>48000 || audio->n>audio->sample_rate*90) {
      api_->DestroyOfflineTtsGeneratedAudio(audio);return Result<std::vector<int16_t>>::failure("语音模型未输出有效音频");
    }
    std::vector<int16_t> output(static_cast<size_t>(audio->n));
    for(size_t i=0;i<output.size();++i) {
      const float v=std::isfinite(audio->samples[i])?std::max(-1.f,std::min(1.f,audio->samples[i])):0;
      output[i]=static_cast<int16_t>(std::lround(v*32767));
    }
    format->sample_rate_hz=audio->sample_rate;format->channels=1;api_->DestroyOfflineTtsGeneratedAudio(audio);
    return Result<std::vector<int16_t>>::success(std::move(output));
  }
 private:
  void clear(){if(tts_)api_->DestroyOfflineTts(tts_);tts_=nullptr;api_.reset();}
  std::mutex mutex_;std::unique_ptr<Library> api_;const SherpaOnnxOfflineTts* tts_=nullptr;
};
}  // namespace
std::unique_ptr<SpeechRecognizer> make_speech_recognizer(){return std::make_unique<Recognizer>();}
std::unique_ptr<SpeechSynthesizer> make_speech_synthesizer(){return std::make_unique<Synthesizer>();}
}  // namespace lingtouch::agent
