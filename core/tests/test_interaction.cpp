#include "lingtouch/interaction.h"
#include "lingtouch/agent/wake.h"
#include "test_harness.h"
#include "../src/monotonic_time.h"
using namespace lingtouch;
LT_TEST(shared_interaction_connects_agent_session_and_encoder) {
  Interaction runtime(default_config().value());
  OccupancyGrid grid;grid.source_frame_id=1;grid.capture_time_ns=monotonic_time_ns();grid.status=GridStatus::kOk;
  grid.cells.fill(CellState::kFree);grid.cells[cell_index(5,1)]=CellState::kOccupied;runtime.update(grid);
  const auto encoded=runtime.encode(UnknownCellPolicy::kFlat);LT_CHECK(encoded);
  if(encoded)LT_CHECK(decode_pcb12(encoded.value().bytes).main[cell_index(5,1)]==Dot::kRaised);
  LT_CHECK(runtime.text("前面有什么"));LT_CHECK(runtime.state().announcement.find("左前方")!=std::string::npos);
  LT_CHECK(runtime.text("帮我找水杯"));LT_CHECK(runtime.state().find_target=="水杯");LT_CHECK(runtime.encode(UnknownCellPolicy::kFlat));
  FindUpdate f;f.target="水杯";f.state=FindState::kReachable;f.distance_m=0.6;f.capture_time_ns=monotonic_time_ns();f.close_view[8]=Dot::kRaised;
  runtime.find(f);const auto near_frame=runtime.encode(UnknownCellPolicy::kFlat);LT_CHECK(near_frame);
  if(near_frame)LT_CHECK(decode_pcb12(near_frame.value().bytes).main[8]==Dot::kRaised);
  runtime.invalidate();const auto blank=runtime.encode(UnknownCellPolicy::kFlat);LT_CHECK(blank);
  if(blank)for(auto d:decode_pcb12(blank.value().bytes).main)LT_CHECK(d==Dot::kFlat);
  runtime.text("不找了");LT_CHECK(runtime.state().mode==ViewMode::kTravel);
}
LT_TEST(missing_speech_is_explicit_and_cancelled_audio_cannot_execute) {
  Interaction runtime(default_config().value());
  LT_CHECK(!runtime.load_speech("this-directory-does-not-exist"));LT_CHECK(!runtime.state().speech_ready);
  LT_CHECK(!runtime.begin_listening());runtime.cancel_listening();
  int16_t silent[320]{};auto result=runtime.audio(silent,320);LT_CHECK(result && !result.value().is_final);
  LT_CHECK(runtime.state().announcement_id==0);LT_CHECK(!runtime.speak("测试"));
  LT_CHECK(runtime.state_json().find("\"speechReady\":false")!=std::string::npos);
}
namespace {
class FakeRecognizer final : public agent::SpeechRecognizer {
 public:
  agent::RecognitionResult next;
  std::string error;
  int resets=0;
  int continuations=0;
  Status load(const std::string&) override{return Status::success();}
  Result<agent::RecognitionResult> accept(const int16_t*,size_t,const agent::AudioFormat&) override {
    return error.empty()?Result<agent::RecognitionResult>::success(next):Result<agent::RecognitionResult>::failure(error);
  }
  Result<agent::RecognitionResult> finish() override{return Result<agent::RecognitionResult>::success(next);}
  void reset() override{++resets;}
  void next_utterance() override{++continuations;}
};
class FakeSynthesizer final : public agent::SpeechSynthesizer {
 public:
  Status load(const std::string&) override{return Status::success();}
  Result<std::vector<int16_t>> synthesize(const std::string&,double,agent::AudioFormat*) override {
    return Result<std::vector<int16_t>>::success({});
  }
};
}
LT_TEST(wake_prefix_requires_all_four_syllables_and_keeps_command_punctuation) {
  LT_CHECK(!agent::wake_command("帮我找杯子"));
  LT_CHECK(!agent::wake_command("不要说灵触随行"));
  LT_CHECK(!agent::wake_command("他说灵触随行，然后切高度图"));
  auto only=agent::wake_command("灵 触 随 行！");LT_CHECK(only && only->empty());
  auto homophone=agent::wake_command("灵处随行，找灵触水杯");LT_CHECK(homophone && *homophone=="找灵触水杯");
  auto tone=agent::wake_command("领处随行，找水杯");LT_CHECK(tone && *tone=="找水杯");
  LT_CHECK(!agent::wake_command("领取随行杯子"));LT_CHECK(!agent::wake_command("灵触导航，找杯子"));
  auto command=agent::wake_command("灵触随行，先别切高度图；帮我找水杯");
  LT_CHECK(command && *command=="先别切高度图；帮我找水杯");
}
LT_TEST(wake_monitor_never_executes_unrequested_background_speech) {
  auto recognizer=std::make_unique<FakeRecognizer>();auto* fake=recognizer.get();
  Interaction runtime(default_config().value(),std::move(recognizer),std::make_unique<FakeSynthesizer>());
  LT_CHECK(runtime.load_speech("fake"));LT_CHECK(runtime.begin_listening(true));
  fake->next={"切到高度图",false};runtime.audio(nullptr,0);
  LT_CHECK(runtime.state().transcript.empty());LT_CHECK(runtime.state().waiting_for_wake);
  fake->next.is_final=true;runtime.audio(nullptr,0);
  LT_CHECK(fake->resets==1);LT_CHECK(fake->continuations==1);
  LT_CHECK(runtime.state().mode==ViewMode::kTravel);LT_CHECK(runtime.state().listening);
  LT_CHECK(runtime.state().announcement_id==0);
  fake->next={"灵触随行",false};runtime.audio(nullptr,0);LT_CHECK(runtime.state().waiting_for_wake);
  fake->next.is_final=true;runtime.audio(nullptr,0);
  LT_CHECK(!runtime.state().waiting_for_wake);LT_CHECK(runtime.state().listening);LT_CHECK(runtime.state().wake_id==1);
  fake->next={"帮我找水杯",true};runtime.audio(nullptr,0);
  LT_CHECK(runtime.state().find_target=="水杯");LT_CHECK(!runtime.state().listening);
  runtime.audio(nullptr,0);LT_CHECK(runtime.state().wake_id==1);
}
LT_TEST(wake_plus_command_executes_once_and_cancel_discards_late_results) {
  auto recognizer=std::make_unique<FakeRecognizer>();auto* fake=recognizer.get();
  Interaction runtime(default_config().value(),std::move(recognizer),std::make_unique<FakeSynthesizer>());
  runtime.load_speech("fake");runtime.begin_listening(true);
  fake->next={"灵触随行，切到高度图",true};runtime.audio(nullptr,0);
  LT_CHECK(runtime.state().mode==ViewMode::kHeight);LT_CHECK(!runtime.state().listening);
  runtime.begin_listening(true);runtime.cancel_listening();
  fake->next={"灵触随行帮我找杯子",true};runtime.audio(nullptr,0);
  LT_CHECK(runtime.state().mode==ViewMode::kHeight);LT_CHECK(runtime.state().find_target.empty());
  runtime.begin_listening();fake->next={"切到出行图",true};runtime.audio(nullptr,0);
  LT_CHECK(runtime.state().mode==ViewMode::kTravel);
  runtime.begin_listening();fake->next={"灵触随行，切到高度图",true};runtime.audio(nullptr,0);
  LT_CHECK(runtime.state().mode==ViewMode::kHeight);
}
LT_TEST(wake_monitor_rearms_on_cap_and_times_out_silently_after_wake) {
  auto recognizer=std::make_unique<FakeRecognizer>();auto* fake=recognizer.get();
  Interaction runtime(default_config().value(),std::move(recognizer),std::make_unique<FakeSynthesizer>());
  runtime.load_speech("fake");runtime.begin_listening(true);
  fake->error="单次收音超过15秒，请分开说";LT_CHECK(runtime.audio(nullptr,0));LT_CHECK(runtime.state().waiting_for_wake);
  fake->error.clear();fake->next={"灵触随行",true};runtime.audio(nullptr,0);
  fake->next={"",true};std::vector<int16_t> silence(32000);
  for(int i=0;i<5;++i)runtime.audio(silence.data(),silence.size());
  LT_CHECK(!runtime.state().listening);LT_CHECK(runtime.state().announcement_id==0);
  LT_CHECK(runtime.state_json().find("\"waitingForWake\":false")!=std::string::npos);
}
LT_TEST_MAIN()
