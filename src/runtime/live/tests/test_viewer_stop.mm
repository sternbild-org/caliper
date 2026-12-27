// Exercise the viewer's private signal handler and the end of its core without a window or a Metal canvas.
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

TEST_CASE("The viewer ends its core when the application ends with the window open") {
    const auto root = make_private_root();
    g_core = make_core(root);
    REQUIRE(g_core);
    const id<NSApplicationDelegate> viewer = [ViewerDelegate new];

    // For Quit, AppKit sends this message and does not close the window first.
    if ([viewer respondsToSelector:@selector(applicationWillTerminate:)]) {
        [viewer applicationWillTerminate:[NSNotification notificationWithName:NSApplicationWillTerminateNotification
                                                                       object:nil]];
    }
    CHECK(g_core == nullptr);
    std::filesystem::remove_all(root);
}
