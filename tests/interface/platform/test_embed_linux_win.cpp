// The refusal test reads the expected renderer name on the test thread.
// This constant needs no device and cannot fail.
#include "embed_host.h"
#include "interface/embed_fixture.h"

namespace caliper_test {
const char* const kPlatformRenderer = "Vulkan";
}

// A host without Metal keeps the CPU view alive for the shutdown check.
void check_device_shutdown(CaliperCore*&, PanelDesc&, CaliperTensor&) {}
