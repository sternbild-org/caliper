// Reads and writes with no time limit while another thread or a signal acts on the wait.
#include <core/platform/fd_io.h>

#include <doctest/doctest.h>

#include <atomic>
#include <csignal>
#include <cstdint>
#include <functional>
#include <future>
#include <limits>
#include <string>
#include <thread>
#include <utility>

#include <pthread.h>
#include <sched.h>
#include <sys/eventfd.h>
#include <unistd.h>
#include "support/platform/thread_state_linux.h"

using namespace caliper_builder::acp;

namespace {

int g_handled[2];   // the signal handler writes one byte to this pipe

// Runs one call on a second thread. The constructor returns when the call waits in the kernel or when it has ended.
class WaitingCall {
public:
    explicit WaitingCall(std::function<IoStatus()> call)
        : thread_([this, call = std::move(call)] {
              tid_ = gettid();
              status_.set_value(call());
              ended_ = true;
              release_.get_future().wait();   // the thread can take a signal after the call too
          }) {
        while (!ended_ && !(tid_ && caliper_test::thread_state(tid_) == 'S')) sched_yield();
    }
    ~WaitingCall() {
        release_.set_value();
        thread_.join();
    }

    // Sends a signal to the thread and returns when the handler has run on it.
    void interrupt() {
        char byte = 0;
        REQUIRE(pthread_kill(thread_.native_handle(), SIGUSR1) == 0);
        REQUIRE(read(g_handled[0], &byte, 1) == 1);
    }
    IoStatus status() { return status_.get_future().get(); }

private:
    std::atomic<pid_t> tid_{0};
    std::atomic<bool> ended_{false};
    std::promise<IoStatus> status_;
    std::promise<void> release_;
    std::thread thread_;
};

// A handler without SA_RESTART for SIGUSR1, and a pipe between two threads.
struct SignalledPipe {
    int ends[2];
    struct sigaction before {};

    SignalledPipe() {
        REQUIRE(detail::make_pipe(ends));
        REQUIRE(detail::set_nonblocking(ends[0]));
        REQUIRE(detail::set_nonblocking(ends[1]));
        REQUIRE(detail::make_pipe(g_handled));
        struct sigaction action {};
        action.sa_handler = [](int) { (void)!write(g_handled[1], "s", 1); };
        REQUIRE(sigaction(SIGUSR1, &action, &before) == 0);
    }
    ~SignalledPipe() {
        sigaction(SIGUSR1, &before, nullptr);
        for (int fd : {ends[0], ends[1], g_handled[0], g_handled[1]}) close(fd);
    }
};

}  // namespace

TEST_CASE("a write with no time limit waits for the reader when poll reports space that the write does not have") {
    // An event counter near its maximum is writable for poll, but it has no space for the value 2. A pipe on macOS has
    // the same state when its buffer is smaller than the size that poll assumes.
    const int counter = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    REQUIRE(counter >= 0);
    std::uint64_t value = std::numeric_limits<std::uint64_t>::max() - 2;
    REQUIRE(write(counter, &value, sizeof value) == sizeof value);
    {
        const std::uint64_t two = 2;
        WaitingCall writer([&] { return detail::write_fd_all(counter, reinterpret_cast<const char*>(&two), sizeof two, -1); });
        REQUIRE(read(counter, &value, sizeof value) == sizeof value);
        CHECK(writer.status() == IoStatus::ok);
    }
    CHECK(read(counter, &value, sizeof value) == sizeof value);
    CHECK(value == 2);
    // The descriptor still refuses to wait for a caller with a time limit.
    CHECK(read(counter, &value, sizeof value) == -1);
    close(counter);
}

TEST_CASE_FIXTURE(SignalledPipe, "a signal does not end a write with no time limit") {
    std::string sent(1u << 20, '\0');   // more than a pipe holds
    for (std::size_t i = 0; i < sent.size(); ++i) sent[i] = static_cast<char>('a' + i % 23);
    WaitingCall writer([&] {
        const IoStatus status = detail::write_fd_all(ends[1], sent.data(), sent.size(), -1);
        close(std::exchange(ends[1], -1));   // the reader below ends at the end of the file
        return status;
    });
    writer.interrupt();
    std::string got;
    char block[4096];
    std::size_t n = 0;
    while (detail::read_fd(ends[0], block, sizeof block, &n, -1) == IoStatus::ok) got.append(block, n);
    CHECK(writer.status() == IoStatus::ok);
    CHECK(got == sent);
}

TEST_CASE_FIXTURE(SignalledPipe, "a signal does not end a read with no time limit") {
    char byte = 0;
    std::size_t n = 0;
    WaitingCall reader([&] { return detail::read_fd(ends[0], &byte, 1, &n, -1); });
    reader.interrupt();
    REQUIRE(detail::write_fd_all(ends[1], "x", 1, -1) == IoStatus::ok);
    CHECK(reader.status() == IoStatus::ok);
    CHECK(byte == 'x');
}
