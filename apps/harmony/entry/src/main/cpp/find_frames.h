#pragma once
#include "find_range.h"
#include <mutex>
namespace lingtouch::finding {
// CameraWorker and UI run in separate N-API environments. Keep exactly one
// requested capture group until its inference completes, never pair by size.
struct Frames {
  std::mutex mutex;
  bool requested=false;
  std::shared_ptr<const FrameBundle> pending,active;
  std::string target;
  GroundEstimate ground;
  void offer(const FrameBundle& f){
    std::lock_guard<std::mutex> l(mutex);
    if(requested && f.color && !f.color->jpeg.empty()){
      pending=std::make_shared<FrameBundle>(f);
      requested=false;
    }
  }
  void clear(){
    std::lock_guard<std::mutex> l(mutex);
    pending.reset();active.reset();requested=false;
  }
};
inline Frames& frames(){static Frames slot;return slot;}
}
