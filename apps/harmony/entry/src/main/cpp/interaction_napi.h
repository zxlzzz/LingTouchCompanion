#pragma once
#include <functional>
#include <memory>
#include "napi/native_api.h"
#include "lingtouch/agent/interaction.h"
#include "lingtouch/engine.h"
void register_interaction_api(napi_env env,napi_value exports,
  std::function<std::shared_ptr<lingtouch::agent::Interaction>()> interaction,
  std::function<std::shared_ptr<lingtouch::Engine>()> engine);
