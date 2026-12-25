#pragma once

#include <memory>
#include "lingtouch/inference.h"

std::unique_ptr<lingtouch::InferenceBackend> make_harmony_lite_backend();
