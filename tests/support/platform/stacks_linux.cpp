#include "stacks.h"
#include "stack_reader_linux.h"
#include <cstdio>
#include <exception>
#include <string>

#include <cerrno>
#include <memory>
#include <unistd.h>
#include <cstddef>
#include <cstdlib>
#include <dirent.h>
#include <execinfo.h>
#include <iterator>
#include <thread>
#include <sys/syscall.h>
#include <sys/socket.h>

namespace caliper_test {
std::atomic<int> trace_output{-1};
static_assert(std::atomic<int>::is_always_lock_free);

static void trace_here(int, siginfo_t* info, void*) {
    const int saved = errno;
    if (info->si_code == SI_TKILL && info->si_pid == getpid()) {
        ThreadTrace trace;
        trace.tid = int(syscall(SYS_gettid));
        trace.count = backtrace(trace.frames, int(std::size(trace.frames)));
        // Each datagram has one stack. The interrupted thread never waits for the reader.
        const size_t size = offsetof(ThreadTrace, frames) + size_t(trace.count > 0 ? trace.count : 0) * sizeof(void*);
        const ssize_t written = send(trace_output.load(), &trace, size, MSG_DONTWAIT | MSG_NOSIGNAL);
        (void)written;
    }
    errno = saved;
}

// Start one reader on the first long case. A thread can exit or block
// the signal. Never wait for a particular thread or a particular trace count.
bool start_stack_reader() {
    struct sigaction previous{}, action{};
    if (sigaction(kStackSignal, nullptr, &previous) != 0 || previous.sa_handler != SIG_DFL) return false;
    // The first call loads libgcc and can allocate. Make it here, because the
    // handler must do neither (backtrace(3), Notes).
    ThreadTrace trace;
    if (backtrace(trace.frames, int(std::size(trace.frames))) <= 0) return false;
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0, fds) != 0) return false;
    action.sa_sigaction = trace_here;
    action.sa_flags = SA_RESTART | SA_SIGINFO;
    sigemptyset(&action.sa_mask);
    trace_output.store(fds[1]);
    if (sigaction(kStackSignal, &action, nullptr) == 0) {
        try {
            std::thread([fd = fds[0]] {
                ThreadTrace result;
                for (;;) {
                    const auto bytes = read(fd, &result, sizeof(result));
                    if (bytes < 0 && errno == EINTR) continue;
                    if (bytes < ssize_t(offsetof(ThreadTrace, frames))) break;
                    std::fprintf(stderr, "Thread %d\n", result.tid);
                    if (result.count > 0) backtrace_symbols_fd(result.frames, result.count, STDERR_FILENO);
                }
            }).detach();
            return true;
        } catch (const std::exception&) {
            sigaction(kStackSignal, &previous, nullptr);
        }
    }
    close(fds[1]);
    close(fds[0]);
    return false;
}

bool dump_thread_stacks() {
    static const bool ready = start_stack_reader();
    if (!ready) return false;
    std::unique_ptr<DIR, int (*)(DIR*)> tasks(opendir("/proc/self/task"), closedir);
    if (!tasks) return false;
    while (auto* task = readdir(tasks.get())) {
        const int tid = std::atoi(task->d_name);
        if (tid > 0) syscall(SYS_tgkill, getpid(), tid, kStackSignal);
    }
    return true;
}
}  // namespace caliper_test
