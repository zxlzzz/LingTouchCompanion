// Synthetic TTS -> ASR -> Agent regression. Does not establish human/noisy-device accuracy.
#include "lingtouch/agent/interaction.h"
#include <cmath>
#include <cstdio>

int main(int argc,char** argv) {
  if(argc!=2){std::fprintf(stderr,"usage: speech_roundtrip MODEL_DIR\n");return 2;}
  using namespace lingtouch;
  auto asr=agent::make_speech_recognizer();auto tts=agent::make_speech_synthesizer();auto parser=agent::make_agent();
  auto a=asr->load(argv[1]),b=tts->load(argv[1]);
  if(!a || !b){std::fprintf(stderr,"FAIL load %s %s\n",a.message.c_str(),b.message.c_str());return 1;}
  using K=UserCommand::Kind;
  struct Example{const char* spoken;K expected;bool execute;};
  const Example examples[]={
    {"切到出行图",K::kShowTravel,true},{"看一下高度",K::kShowHeight,true},
    {"帮我找水杯",K::kFind,true},{"不找了",K::kStopFind,true},
    {"帮我对准楼梯",K::kAlignStairs,true},{"不用对准了",K::kStopAlignStairs,true},
    {"前面有什么",K::kDescribeAhead,true},{"再说一遍",K::kRepeat,true},
    {"你能做什么",K::kHelp,true},{"先别切高度图",K::kShowHeight,false},
    {"今天天气不错",K::kHelp,false}
  };
  int failures=0;
  for(const auto& example:examples) {
    agent::AudioFormat format;auto wave=tts->synthesize(example.spoken,1,&format);
    if(!wave){std::printf("FAIL tts %s\n",example.spoken);++failures;continue;}
    // Linear resampling is only test plumbing; microphones are configured to 16kHz.
    std::vector<int16_t> input(wave.value().size()*16000/static_cast<size_t>(format.sample_rate_hz));
    for(size_t i=0;i<input.size();++i){const double at=i*double(format.sample_rate_hz)/16000;const size_t lo=static_cast<size_t>(at),hi=std::min(lo+1,wave.value().size()-1);
      input[i]=static_cast<int16_t>(wave.value()[lo]*(1-(at-lo))+wave.value()[hi]*(at-lo));}
    asr->reset();agent::RecognitionResult recognized;bool ok=true;
    for(size_t i=0;i<input.size();i+=1600){auto r=asr->accept(input.data()+i,std::min<size_t>(1600,input.size()-i),{});
      if(!r){ok=false;break;}recognized=r.value();if(recognized.is_final)break;}
    if(!recognized.is_final){auto r=asr->finish();if(r)recognized=r.value();else ok=false;}
    auto command=parser->respond({recognized.text,{}});
    ok=ok && command && (example.execute ? command.value().commands.size()==1 && command.value().commands[0].kind==example.expected : command.value().commands.empty());
    if(ok && example.expected==K::kFind)ok=command.value().commands[0].target=="水杯";
    std::printf("%s input=%s transcript=%s\n",ok?"PASS":"FAIL",example.spoken,recognized.text.c_str());
    failures+=!ok;
  }
  std::printf("SYNTHETIC ONLY: %zu cases, %d failures; not real-user/device acceptance\n",sizeof(examples)/sizeof(examples[0]),failures);
  return failures?1:0;
}
