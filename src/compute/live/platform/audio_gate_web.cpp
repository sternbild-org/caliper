#include "compute/live/audio_gate.h"

#include <emscripten.h>

namespace caliper_audio {

bool enabled() noexcept {
    return EM_ASM_INT({
        return !!(Module["caliperConfig"] && Module["caliperConfig"]["audio"] === true) ? 1 : 0;
    }) != 0;
}

const char* backend_override() noexcept {
    return "";
}

}  // namespace caliper_audio
