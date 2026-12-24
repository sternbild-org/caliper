#include "compute/live/audio_gate.h"

#include <cstdlib>
#include <cstring>
#include "protocol/env_gen.h"

namespace caliper_audio {

bool enabled() noexcept {
    const char* v = std::getenv(caliper_env::kAudio);
    return v != nullptr && std::strcmp(v, "1") == 0;
}

const char* backend_override() noexcept {
    const char* v = std::getenv(caliper_env::kAudioBackend);
    return v != nullptr ? v : "";
}

}  // namespace caliper_audio
