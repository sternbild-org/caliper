// The owner of the signal handler functions (src/core/platform/signal_handler.h).
#include <doctest/doctest.h>

#include "core/platform/signal_handler.h"

#include <atomic>
#include <mutex>
#include <pthread.h>
#include <signal.h>
#include <thread>

using caliper::platform::restore_signal_action;
using caliper::platform::set_signal_handler;

namespace {

std::atomic<int> handled{0};
static_assert(std::atomic<int>::is_always_lock_free, "a signal handler counts its signals");
extern "C" void count_signal(int) { ++handled; }
extern "C" void earlier_handler(int) {}

struct sigaction held_action(int signal) {
    struct sigaction action {};
    REQUIRE(sigaction(signal, nullptr, &action) == 0);
    return action;
}

}  // namespace

// The receiver is nearly always inside a lock or an unlock. ThreadSanitizer does its own locked work
// there, and the atomic operation of the handler needs the same lock. With std::signal on macOS, 317 of
// 1,000 processes did not survive one such signal, thus 200 signals do not pass by chance.
TEST_CASE("signal handler: each signal to a thread that locks a mutex runs the handler") {
    constexpr int kSignals = 200;
    handled = 0;
    const auto earlier = set_signal_handler(SIGUSR1, count_signal);
    REQUIRE(earlier);
    std::mutex mutex;
    std::thread receiver([&mutex] {
        while (handled < kSignals) const std::lock_guard<std::mutex> lock(mutex);
    });
    for (int sent = 1; sent <= kSignals; ++sent) {
        // The receiver ends only after the last signal, thus its thread exists here.
        REQUIRE(pthread_kill(receiver.native_handle(), SIGUSR1) == 0);
        while (handled < sent) std::this_thread::yield();
    }
    receiver.join();
    CHECK(handled == kSignals);
    restore_signal_action(earlier);
}

TEST_CASE("signal handler: the action has the meaning of std::signal and the earlier one comes back whole") {
    struct sigaction original {};
    struct sigaction action {};
    action.sa_handler = earlier_handler;
    action.sa_flags = SA_NODEFER;
    sigemptyset(&action.sa_mask);
    sigaddset(&action.sa_mask, SIGUSR2);
    REQUIRE(sigaction(SIGUSR1, &action, &original) == 0);
    // The system can add flags of its own, thus the comparison is with what it holds.
    const struct sigaction before = held_action(SIGUSR1);

    const auto earlier = set_signal_handler(SIGUSR1, count_signal);
    REQUIRE(earlier);
    const struct sigaction installed = held_action(SIGUSR1);
    CHECK(installed.sa_handler == count_signal);
    CHECK((installed.sa_flags & SA_RESTART) != 0);
    CHECK((installed.sa_flags & SA_NODEFER) == 0);
    CHECK(sigismember(&installed.sa_mask, SIGUSR2) == 0);

    restore_signal_action(earlier);
    const struct sigaction after = held_action(SIGUSR1);
    CHECK(after.sa_handler == earlier_handler);
    CHECK(after.sa_flags == before.sa_flags);
    CHECK(sigismember(&after.sa_mask, SIGUSR2) == 1);
    CHECK(sigaction(SIGUSR1, &original, nullptr) == 0);
}

TEST_CASE("signal handler: a refused signal gives no earlier action") {
    const auto earlier = set_signal_handler(SIGKILL, count_signal);
    CHECK_FALSE(earlier);
    restore_signal_action(earlier);
}
