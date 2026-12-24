// A POSIX host must supply a real probe result for the fallback.
#include "protocol/base/machine_budget.h"
#include "support/scoped_env.h"
#include <doctest/doctest.h>

using caliper_test::ScopedEnv;
using caliper_host::physical_ram_bytes;

TEST_CASE("machine_budget: an invalid override still reports physical RAM on a POSIX host") {
    ScopedEnv bad_ram("CALIPER_MACHINE_RAM_BYTES", "zero");
    CHECK(physical_ram_bytes() > 0);
}
