// Linux accepts the reader command even without the kernel. No stream
// starts. The exit code distinguishes a required device from a skip.
#include "compute/live/tests/live_fixture.h"

int run_cuda_reader(const char*, const char*, const char*) {
    return caliper_test::require_gpu() ? 1 : caliper_test::kSkipExitCode;
}
