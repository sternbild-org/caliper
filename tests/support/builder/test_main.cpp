// The doctest main of the builder tests. Some of them start Caliper App, thus it counts the GPU skips.
#define DOCTEST_CONFIG_IMPLEMENT
#include "../gpu_skip.h"
CALIPER_GPU_TEST_MAIN()
