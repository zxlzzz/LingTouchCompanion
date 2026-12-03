#pragma once
#include "napi/native_api.h"
#include "lingtouch/engine.h"
#include <functional>
#include <memory>

namespace lingtouch { class DebugRecording; class ImuInput; }
void register_recording_api(napi_env env, napi_value exports,
    std::function<std::shared_ptr<lingtouch::Engine>()> engine,
    std::shared_ptr<lingtouch::DebugRecording> recording, lingtouch::ImuInput* imu,
    std::function<void()> invalidate);
