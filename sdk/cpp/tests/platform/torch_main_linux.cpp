// Starts the LibTorch tests with the Linux GPU test runner.
#define DOCTEST_CONFIG_IMPLEMENT
#include "support/gpu_skip.h"
CALIPER_GPU_TEST_MAIN()
#include "support/test_notice.h"
