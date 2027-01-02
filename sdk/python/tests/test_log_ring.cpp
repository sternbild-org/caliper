// A reader keeps its copy after the native callback writes from another thread.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "log_ring.h"

#include "runtime/instrument_host/log_level.h"

#include <doctest/doctest.h>

#include <thread>

TEST_CASE("A log snapshot retains its lines across a callback on another thread") {
    caliper_py::LogRing ring(nullptr);
    ring.push(1, "first");
    const auto snapshot = ring.lines();
    std::thread writer([&] { caliper_py::LogRing::receive(&ring, 2, "second"); });
    writer.join();

    REQUIRE(snapshot.size() == 1);
    const auto lines = ring.lines();
    REQUIRE(lines.size() == 2);
    CHECK(snapshot.front() == lines.front());
    CHECK(lines.back() == ring.last());
    CHECK(lines.back() == "warn: second");
}

TEST_CASE("The native log and host column use the service levels") {
    caliper_py::LogRing ring(nullptr);
    for (uint32_t level = CALIPER_LOG_DEBUG; level <= CALIPER_LOG_ERROR; ++level) {
        ring.push(static_cast<int>(level), "message");
        CHECK(ring.last() == std::string(caliper_host::log_label(level).name) + ": message");
    }
    CHECK(std::string(caliper_host::log_label(CALIPER_LOG_INFO).column) == "INFO ");
}

TEST_CASE("An invalid callback level uses the service fallback") {
    caliper_py::LogRing ring(nullptr);
    ring.push(CALIPER_LOG_INFO, "message");
    const auto info = ring.last();
    for (int level : {-1, CALIPER_LOG_ERROR + 1}) {
        ring.push(level, "message");
        CHECK(ring.last() == info);
    }
}
