#include "embed_host.h"

namespace caliper_test {
// Hosts without Linux Vulkan report the missing fallback and name both platforms.
const char* const kNoFallbackNotice =
    ", and there is no fallback renderer until the WebGPU fallback through Dawn lands";
const char* const kGlAdvice =
    "unset it, and Caliper draws with Metal on macOS and Vulkan on Windows\n";
}
