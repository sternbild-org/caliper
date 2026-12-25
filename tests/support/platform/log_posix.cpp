#include "stacks.h"
#include <pthread.h>
#include <signal.h>

void caliper_test::protect_report_pipe() {
    // A closed log pipe must not send SIGPIPE to the test. This thread exits after the report.
    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &blocked, nullptr);
}
