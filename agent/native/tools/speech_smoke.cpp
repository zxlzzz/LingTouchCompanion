// Explicit integration smoke, not a real-user accuracy benchmark.
#include "lingtouch/agent/interaction.h"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>

int main(int argc,char** argv) {
  if(argc<3){std::fprintf(stderr,"usage: speech_smoke MODEL_DIR WAV_16K [OUTPUT_WAV]\n");return 2;}
  lingtouch::agent::Interaction runtime(lingtouch::default_config().value());
  auto start=std::chrono::steady_clock::now();auto loaded=runtime.load_speech(argv[1]);
  if(!loaded){std::fprintf(stderr,"FAIL load: %s\n",loaded.message.c_str());return 1;}
  std::printf("PASS load ASR+TTS %.3fs\n",std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count());
  std::ifstream source(argv[2],std::ios::binary);std::vector<uint8_t> wav((std::istreambuf_iterator<char>(source)),{});
  if(wav.size()<44 || wav[24]!=0x80 || wav[25]!=0x3e || wav[22]!=1 || wav[34]!=16){std::fprintf(stderr,"Need canonical 16kHz mono PCM16 WAV\n");return 2;}
  std::vector<int16_t> pcm((wav.size()-44)/2);for(size_t i=0;i<pcm.size();++i)pcm[i]=static_cast<int16_t>(wav[44+2*i]|wav[45+2*i]<<8);
  runtime.begin_listening();start=std::chrono::steady_clock::now();
  for(size_t i=0;i<pcm.size() && runtime.state().listening;i+=1600) {
    auto result=runtime.audio(pcm.data()+i,std::min<size_t>(1600,pcm.size()-i));
    if(!result){std::fprintf(stderr,"FAIL ASR: %s\n",result.error().c_str());return 1;}
  }
  auto final=runtime.finish_listening();if(!final){std::fprintf(stderr,"FAIL finish: %s\n",final.error().c_str());return 1;}
  const auto recognized=runtime.state().transcript;
  if(recognized.empty()){std::fprintf(stderr,"FAIL empty transcript\n");return 1;}
  std::printf("PASS ASR %.3fs text=%s\n",std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count(),recognized.c_str());
  start=std::chrono::steady_clock::now();auto audio=runtime.speak("左前方约两米有障碍，请再说一遍");
  if(!audio || audio.value().size()<=44){std::fprintf(stderr,"FAIL TTS: %s\n",audio?"empty":audio.error().c_str());return 1;}
  std::printf("PASS TTS %.3fs bytes=%zu\n",std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count(),audio.value().size());
  if(argc>3){std::ofstream out(argv[3],std::ios::binary);out.write(reinterpret_cast<const char*>(audio.value().data()),audio.value().size());if(!out)return 1;}
  std::puts("NOTE: file/model smoke only; no real microphone, speaker, device accuracy or latency acceptance.");return 0;
}
