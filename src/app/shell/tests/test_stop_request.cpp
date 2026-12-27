// The stop request of the app and of caliper shot --api
// (src/app/shell/stop_request.h).
#include <doctest/doctest.h>

#include "app/shell/stop_request.h"
#include "installed_handler.h"

#include <atomic>
#include <csignal>
#include <thread>

namespace {
extern "C" void earlier_handler(int) {}
}  // namespace

// The C runtime of Windows calls the handler of Ctrl+C on a thread of its own
// while the frame thread reads the request. The test does the same with the
// installed handler. It does not use std::raise, because the thread sanitizer
// can defer a real signal and then misses a request that is not atomic.
TEST_CASE("stop request: a signal handler on another thread ends the loop that reads it") {
    const auto original = std::signal(SIGTERM, earlier_handler);
    {
        const caliper_host::SignalStop stop({SIGTERM});
        const auto installed = installed_handler(SIGTERM);
        REQUIRE(installed != earlier_handler);
        CHECK_FALSE(stop.request().requested());
        std::atomic<bool> reading{false};
        std::thread runtime([&reading, installed] {
            while (!reading) std::this_thread::yield();
            installed(SIGTERM);
        });
        while (!stop.request().requested()) {
            reading = true;
            std::this_thread::yield();
        }
        runtime.join();
    }
    // The object put the earlier handler back.
    CHECK(installed_handler(SIGTERM) == earlier_handler);
    std::signal(SIGTERM, original);
}
