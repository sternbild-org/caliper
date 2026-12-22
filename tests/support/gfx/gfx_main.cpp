// The graphics runner reports skipped GPU cases to CTest through gpu_skip.h.
#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>
#include "support/gpu_skip.h"

CALIPER_GPU_TEST_MAIN()
