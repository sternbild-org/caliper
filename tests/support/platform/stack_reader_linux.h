#pragma once

#include <atomic>
#include <limits.h>
#include <signal.h>

namespace caliper_test {

// A child debugger cannot normally attach to its parent on Linux. Capture
// the frames on the thread and resolve their names outside the handler.
struct ThreadTrace {
    int tid;
    int count;
    void* frames[PIPE_BUF / sizeof(void*) - 1];
};
static_assert(sizeof(ThreadTrace) <= PIPE_BUF);

// The workspace lock needs SIGURG for cancellation. Linux ignores SIGWINCH
// by default, and trace_here accepts only signals from our own threads.
constexpr int kStackSignal = SIGWINCH;

extern std::atomic<int> trace_output;
bool start_stack_reader();

}  // namespace caliper_test
