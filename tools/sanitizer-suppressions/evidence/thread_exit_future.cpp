// Evidence for tools/sanitizer-suppressions/tsan-linux.txt, "Shared State of a Future at Thread Exit".
//
// A worker calls std::promise::set_value_at_thread_exit, and the main thread releases the promise
// before the worker ends. The exit handler in libstdc++.so then releases the last reference and
// frees the shared state. The reference counts are atomic, thus the two releases have an order.
// The handler is library code without ThreadSanitizer instrumentation, thus the runtime does not
// see its atomic operation and reports the free as a data race with the release of the main thread.
//
// Build and run (Clang with libstdc++, Linux):
//   clang++ -std=c++20 -O2 -fsanitize=thread -g thread_exit_future.cpp -o thread_exit_future
//   ./thread_exit_future library   one report in std::_Sp_counted_ptr_inplace<...>::_M_destroy
//   ./thread_exit_future program   no report: the worker releases its reference in this file
//
//   ./thread_exit_future loop      the same report from a free schedule
// Results on Ubuntu 24.04 arm64 with Clang 18.1.3 and libstdc++.so.6.0.33, 22 December 2026, three
// runs of each: as listed. The library has no __tsan symbol. With tsan-linux.txt, library and loop
// give no report, and the loop matches the entry in 11307 of 20000 rounds.
//
// Each hand-over from the worker to the main thread uses an atomic that TSan sees. Only the flag
// that lets the worker end after the release is hidden. A visible flag would give the two releases
// a second order and hide the report. The loop has no hidden flag.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <future>
#include <memory>
#include <thread>
#include <unistd.h>

static volatile bool g_released = false;
__attribute__((no_sanitize("thread"))) static bool released() { return g_released; }
__attribute__((no_sanitize("thread"))) static void set_released() { g_released = true; }

static void ordered(bool library) {
    auto promise = std::make_unique<std::promise<void>>();
    auto state = std::make_shared<int>(0);
    std::atomic<bool> holds{false};
    std::thread worker([&] {
        // The library keeps a weak reference to the shared state until the thread ends.
        std::weak_ptr<int> reference;
        if (library) promise->set_value_at_thread_exit();
        else reference = state;
        holds.store(true, std::memory_order_release);
        while (!released()) usleep(200);
    });
    while (!holds.load(std::memory_order_acquire)) usleep(200);
    promise.reset();
    state.reset();
    set_released();
    worker.join();
}

static void loop() {
    for (int round = 0; round < 20000; ++round) {
        std::thread worker;
        {
            std::promise<void> exited;
            std::atomic<bool> holds{false};
            worker = std::thread([&] {
                exited.set_value_at_thread_exit();
                holds.store(true, std::memory_order_release);
            });
            exited.get_future().wait();
            while (!holds.load(std::memory_order_acquire)) {}
        }
        worker.join();
    }
}

int main(int argc, char** argv) {
    const char* mode = argc == 2 ? argv[1] : "";
    if (!strcmp(mode, "library")) ordered(true);
    else if (!strcmp(mode, "program")) ordered(false);
    else if (!strcmp(mode, "loop")) loop();
    else {
        fprintf(stderr, "usage: thread_exit_future library|program|loop\n");
        return 2;
    }
    puts("all references are released");
    return 0;
}
