// Linux and Windows report device capacity through the CUDA total.
// Check the caller's sample without a second query.
#include "protocol/base/machine_budget.h"
#include <doctest/doctest.h>

void check_device_override(const caliper_host::MachineMemory& memory, uint64_t bytes) {
    CHECK(memory.cuda_total_bytes == bytes);
}
