#pragma once

#include <string>

namespace naddle::voice {

struct VoiceCapability {
  bool available{false};
  std::string detail{"Local Voice Clip capability probing requires Windows."};
};

// Inspects installed local capability metadata only. Does not create a recognizer or audio input.
[[nodiscard]] VoiceCapability probe_voice_capability();
[[nodiscard]] std::string format_voice_capability(const VoiceCapability& capability);

}  // namespace naddle::voice
