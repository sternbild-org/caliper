// Check both Metal limits on the caller thread. The caller owns the probe.
#include "protocol/base/machine_budget.h"
#include <doctest/doctest.h>

void check_device_override(const caliper_host::MachineMemory& memory, uint64_t bytes) {
    CHECK(memory.metal_working_set_bytes == bytes);
    CHECK(memory.metal_max_buffer_bytes == bytes);
}
