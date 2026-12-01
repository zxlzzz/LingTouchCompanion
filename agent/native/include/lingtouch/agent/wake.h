#pragma once

#include <optional>
#include <string>

namespace lingtouch::agent {
// Four-syllable utterance-prefix match, with local ASR homophone tolerance for the wake name only.
// Empty value means wake phrase alone; nullopt means no wake.
// Quoted/negated/background mentions do not arm command execution.
std::optional<std::string> wake_command(const std::string& transcript);
}
