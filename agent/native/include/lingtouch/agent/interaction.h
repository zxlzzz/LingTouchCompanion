// 两端共享的 Agent / Session 衔接。平台侧串行驱动语音；相机只交 Engine，定时把新结果送这里。
#pragma once
#include <mutex>
#include <optional>
#include "lingtouch/agent/agent.h"
#include "lingtouch/agent/speech.h"

namespace lingtouch::agent {
struct InteractionState {
  ViewMode mode=ViewMode::kTravel;
  uint64_t revision=0, announcement_id=0;
  uint64_t wake_id=0;
  uint64_t help_request_id=0;
  std::string announcement, unavailable, find_target, transcript;
  bool frame_available=false, speech_ready=false, listening=false, align_stairs=false;
  bool waiting_for_wake=false;
  std::string speech_error;
};
class Interaction {
 public:
  explicit Interaction(const Config& config);
  Interaction(const Config& config, std::unique_ptr<SpeechRecognizer> recognizer,
              std::unique_ptr<SpeechSynthesizer> synthesizer);
  ~Interaction();
  Status text(const std::string& text);
  void button();
  void update(const OccupancyGrid& grid);
  void height(const HeightGrid& grid);
  void find(const FindUpdate& update);
  void stairs(const SessionStairUpdate& update);
  void stairs(const StairUpdate& update);
  void scene(const SessionSceneUpdate& update);
  void hazard(const HazardAlert& alert);
  void invalidate();
  InteractionState state();
  std::string state_json();
  Result<Pcb12Encoded> encode(UnknownCellPolicy policy);
  Status load_speech(const std::string& root);
  Status begin_listening(bool wait_for_wake=false);
  Result<RecognitionResult> audio(const int16_t* pcm,size_t size);
  Result<RecognitionResult> finish_listening();
  void cancel_listening();
  Result<std::vector<uint8_t>> speak(const std::string& text);
 private:
  Result<RecognitionResult> finalize(Result<RecognitionResult> result);
  const Config config_;
  std::unique_ptr<Agent> agent_;
  std::unique_ptr<Session> session_;
  std::recursive_mutex mutex_;
  std::mutex speech_mutex_;
  std::unique_ptr<SpeechRecognizer> recognizer_;
  std::unique_ptr<SpeechSynthesizer> synthesizer_;
  InteractionState state_;
  std::optional<HandleFrame> frame_;
  uint64_t last_frame_id_=0;
  int64_t last_capture_ns_=0;
  bool wake_command_pending_=false;
  size_t wake_wait_samples_=0;
};
}  // namespace lingtouch::agent
