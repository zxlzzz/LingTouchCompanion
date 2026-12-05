#pragma once
#include "../../../../../common/rotation_session.h"

namespace lingtouch {
inline RotationSession& harmony_rotation() {
  static RotationSession session("harmony_live");
  return session;
}

// The camera Worker and UI load separate NAPI Api objects in the same process.
// Keep capture metadata next to the shared rotation session, not in the UI Api.
struct HarmonyRotationFrame {
  std::mutex mutex;
  uint64_t id = 0;
  int64_t capture_ns = 0;
  bool receiving = false;
};
inline HarmonyRotationFrame& harmony_rotation_frame() {
  static HarmonyRotationFrame frame;
  return frame;
}
inline void publish_rotation_frame(uint64_t id, int64_t capture_ns, bool receiving) {
  auto& frame = harmony_rotation_frame();
  std::lock_guard<std::mutex> lock(frame.mutex);
  frame.id = id;
  frame.capture_ns = capture_ns;
  frame.receiving = receiving;
}
inline void stop_rotation_frames() {
  auto& frame = harmony_rotation_frame();
  std::lock_guard<std::mutex> lock(frame.mutex);
  frame.receiving = false;
}
inline void reset_rotation_frames() {
  auto& frame = harmony_rotation_frame();
  std::lock_guard<std::mutex> lock(frame.mutex);
  frame.id = 0;
  frame.capture_ns = 0;
  frame.receiving = false;
  harmony_rotation().reset("camera_stream_reset");
}
inline std::string harmony_rotation_snapshot(int64_t now) {
  auto& frame = harmony_rotation_frame();
  std::lock_guard<std::mutex> lock(frame.mutex);
  return harmony_rotation().snapshot(frame.id, frame.capture_ns, now, frame.receiving);
}
} // namespace lingtouch
