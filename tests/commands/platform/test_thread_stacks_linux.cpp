// The stack reporter of the long-test notice (tests/support/test_thread_stacks.h) on a thread
// that waits in the kernel. A sanitizer build adds the frame of its interceptor to such a wait.
#include <doctest/doctest.h>

#include "support/platform/stack_reader_linux.h"

#include <cstddef>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <poll.h>

namespace {

// The signal is pending and blocked at the call. The mask of ppoll admits it, thus the
// handler runs on the stack of this wait. The result is the return address in the caller.
[[gnu::noinline]] void* wait_for_signal(int& result) {
    sigset_t open;
    sigemptyset(&open);
    pollfd none{-1, 0, 0};
    result = ppoll(&none, 1, nullptr, &open);
    return __builtin_return_address(0);
}

TEST_CASE("The stack of a waiting thread includes the caller of the wait") {
    // A later job must still be able to wait for the workspace lock.
    struct sigaction previous{}, current{};
    REQUIRE(sigaction(SIGURG, nullptr, &previous) == 0);
    REQUIRE(caliper_test::start_stack_reader());
    REQUIRE(sigaction(SIGURG, nullptr, &current) == 0);
    CHECK(current.sa_handler == previous.sa_handler);
    int fds[2];
    REQUIRE(socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, fds) == 0);
    // Read the trace of the handler here instead of the printed names.
    caliper_test::trace_output.store(fds[1]);
    sigset_t blocked, before;
    sigemptyset(&blocked);
    sigaddset(&blocked, caliper_test::kStackSignal);
    REQUIRE(pthread_sigmask(SIG_BLOCK, &blocked, &before) == 0);
    const int self = int(syscall(SYS_gettid));
    REQUIRE(syscall(SYS_tgkill, getpid(), self, caliper_test::kStackSignal) == 0);

    int result = 0;
    void* const caller = wait_for_signal(result);
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
    CHECK(result == -1);

    caliper_test::ThreadTrace trace;
    REQUIRE(read(fds[0], &trace, sizeof(trace)) > ssize_t(offsetof(caliper_test::ThreadTrace, frames)));
    CHECK(trace.tid == self);
    // An unwinder gives the return address, or the address one byte before it.
    CHECK(std::any_of(trace.frames, trace.frames + trace.count, [caller](void* frame) {
        return frame == caller || static_cast<char*>(frame) + 1 == caller;
    }));
    close(fds[0]);
    close(fds[1]);
}

} // namespace
