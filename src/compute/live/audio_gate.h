#pragma once

namespace caliper_audio {

// Read the current host configuration. Audio needs explicit consent.
// An empty backend name leaves the device choice to the audio engine.
bool enabled() noexcept;
const char* backend_override() noexcept;

}  // namespace caliper_audio
