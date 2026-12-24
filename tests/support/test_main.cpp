// The doctest main of the suites that need the clock of the interface. One of them starts Caliper App,
// thus it counts the GPU skips.
#define DOCTEST_CONFIG_IMPLEMENT
#include "gpu_skip.h"

#include "interface_engine/test_clock.h"

CALIPER_GPU_TEST_MAIN()

namespace {
ScopedUiClock test_clock;
} // namespace
