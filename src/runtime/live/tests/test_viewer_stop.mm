// Exercise the viewer's private signal handler without a window or a Metal canvas.
#define main viewer_main
#include "runtime/live/viewer_main.mm"
#undef main

#include <doctest/doctest.h>

#include <atomic>
#include <thread>

TEST_CASE("The headless viewer observes a worker stop before the join") {
    const auto previous = signal(SIGTERM, on_stop);
    REQUIRE(previous != SIG_ERR);
    const auto installed = signal(SIGTERM, SIG_IGN);
    signal(SIGTERM, installed);
    REQUIRE(installed == on_stop);
    REQUIRE_FALSE(stop_requested());

    // The sanitizer can defer a real signal. Call the installed handler
    // directly and synchronize only the start of the stop check.
    std::atomic<bool> checking{false};
    std::thread worker([&checking, installed] {
        while (!checking.load()) std::this_thread::yield();
        installed(SIGTERM);
    });
    checking.store(true);
    while (!stop_requested()) std::this_thread::yield();
    CHECK(stop_requested());
    worker.join();
    signal(SIGTERM, previous);
}
