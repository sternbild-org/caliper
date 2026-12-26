// A reader keeps its copy after the native callback writes from another thread.
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "log_ring.h"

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
