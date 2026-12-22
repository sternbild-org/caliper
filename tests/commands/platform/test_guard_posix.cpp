#include "../guard_fixture.h"
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

static void arm_child_guard() {
    // The child inherits the test runner's signal handlers. Start with the
    // default disposition so only the kernel reports the deliberate fault
    // to the parent, independent of which case first installed the guard.
    struct sigaction action {};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGSEGV, &action, nullptr) || sigaction(SIGBUS, &action, nullptr))
        _exit(EXIT_FAILURE);  // The parent requires termination by signal.
    (void)guarded_call([] {});
}

static bool expected_termination_signal(int status) {
    const int signal = WTERMSIG(status);
    // POSIX hosts report an invalid memory access with either signal.
    return signal == SIGSEGV || signal == SIGBUS;
}

void exercise_concurrent_fault();
void check_concurrent_fault() {
    // Frame thread and job workers now guard at the same time. Once something
    // has displaced the guard's handlers (doctest around every case, Python's
    // faulthandler for an interpreter's lifetime) the re-arm is shared: the
    // call that finishes first must not restore the displacer while another
    // thread's guarded call is still running.
    // Displace it here, so the case does not depend on which ran before it:
    // arm the guard, then install a handler over it. Reaching that handler
    // means a fault went unguarded; it ends the binary with a telling code.
    (void)guarded_call([] {});
    struct sigaction displacer {}, saved_segv {}, saved_bus {};
    displacer.sa_handler = [](int) { _exit(97); };
    sigemptyset(&displacer.sa_mask);
    sigaction(SIGSEGV, &displacer, &saved_segv);
    sigaction(SIGBUS, &displacer, &saved_bus);
    exercise_concurrent_fault();
    sigaction(SIGSEGV, &saved_segv, nullptr);
    sigaction(SIGBUS, &saved_bus, nullptr);
}
TEST_CASE("guard: a fault outside any guarded region still terminates") {
    if (skip_deliberate_fault()) return;
    // The guard must pass a fault outside guarded_call to the default handler.
    pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        arm_child_guard();
        volatile int* p = nullptr;
        *p = 1;
        _exit(0);                                      // not reached
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status));
    CHECK(expected_termination_signal(status));
}

TEST_CASE("guard: a host-internal job that faults still takes the process down") {
    if (skip_deliberate_fault()) return;
    // JobSystem::submit() is the host's own path and stays unguarded on
    // purpose: a host bug must fail loudly, not become a failed job. A forked
    // child arms the guard (so its handlers are in place and chaining), then
    // faults in an unguarded job; it must die BY THE SIGNAL. Exit code 3 would
    // mean the fault was swallowed into a failed job. Bounded wait: a hung
    // child is killed and reported, never waited on forever.
    pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        arm_child_guard();
        JobSystem js;
        uint64_t id = js.submit("host-internal", [](void*, const CaliperJobControl*) {
            volatile int* p = nullptr;
            *p = 1;
        }, nullptr);
        (void)wait_for([&] { return !js.is_running(id); }, 5000);
        _exit(js.failed(id) ? 3 : 0);                // not reached
    }
    int status = 0;
    pid_t got = 0;
    const bool exited = wait_for([&] {
        got = waitpid(pid, &status, WNOHANG);
        return got == pid;
    }, 20000);
    if (!exited) { kill(pid, SIGKILL); waitpid(pid, &status, 0); }
    REQUIRE(exited);
    CHECK(WIFSIGNALED(status));
    CHECK(expected_termination_signal(status));
}
