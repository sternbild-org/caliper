// A system counter can reset between reads. No synthetic sample may hide it.
#include "core/platform/feed_provider_linux.h"
#include <doctest/doctest.h>
#include <sstream>

using namespace caliper_host::procfs;

TEST_CASE("feed provider: Linux CPU totals exclude duplicate guest ticks") {
    std::istringstream stat("cpu 10 2 3 66 4 1 2 2 8 1\n");
    auto tick = cpu(stat);
    REQUIRE(tick);
    CHECK(tick->busy == 20);
    CHECK(tick->idle == 70);
    CHECK(utilization(*tick, {25, 85}) == 25.0f);
    CHECK_FALSE(utilization(*tick, *tick));
    CHECK_FALSE(utilization(*tick, {21, 69}));
}

TEST_CASE("feed provider: Linux memory requires available bytes in the same units") {
    std::istringstream valid("MemAvailable: 25 kB\nMemFree: 5 kB\nMemTotal: 100 kB\n");
    CHECK(memory(valid) == 75.0f);
    for (auto text : {"MemTotal: 2 kB", "MemTotal: 2 kB\nMemAvailable: 3 kB",
                      "MemTotal: 2 kB\nMemAvailable: 1 MB"}) {
        std::istringstream invalid(text);
        CHECK_FALSE(memory(invalid));
    }
}
