// The Vulkan part of caliper_embed_tests: the renderer that a refusal names on Linux and Windows.
// The renderer name is a constant, thus the test does not read its expectation from the core.
#include "embed_host.h"
#include "interface/embed_fixture.h"

namespace caliper_test {
const char* const kPlatformRenderer = "Vulkan";
}

// A host without Metal keeps the CPU view alive for the shutdown check.
void check_device_shutdown(CaliperCore*&, PanelDesc&, CaliperTensor&) {}
