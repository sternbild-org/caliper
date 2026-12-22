// The doctest main of a suite that has cases with and without a GPU, or no GPU case at all.
#define DOCTEST_CONFIG_IMPLEMENT
#include "gpu_skip.h"

#include "interface_engine/test_clock.h"

CALIPER_GPU_TEST_MAIN()

namespace {
ScopedUiClock test_clock;
} // namespace
