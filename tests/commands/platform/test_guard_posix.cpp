#include "../guard_fixture.h"
#include "core/platform/child_process.h"
#include "protocol/base/app_paths.h"
#include "runtime/instrument_process/parent_watch.h"
#include <csignal>
#include <future>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

TEST_CASE("loader: an instrument process can end its watch while its parent lives") {
    const pid_t parent = getppid();
    {
        caliper_surface::ParentWatch watch(parent);
        REQUIRE(watch.running());
    }
    CHECK(getppid() == parent);
}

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
static char* fault_page = nullptr;

TEST_CASE("guard: the crash reporter of an embedder gets the address of a fault outside guarded regions") {
    if (skip_deliberate_fault()) return;
    const size_t bytes = size_t(sysconf(_SC_PAGESIZE));
    void* page = mmap(nullptr, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    REQUIRE(page != MAP_FAILED);
    fault_page = static_cast<char*>(page);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        struct sigaction reporter {};
        reporter.sa_flags = SA_SIGINFO;
        reporter.sa_sigaction = [](int, siginfo_t* info, void*) { _exit(info->si_addr == fault_page ? 42 : 43); };
        sigemptyset(&reporter.sa_mask);
        sigaction(SIGSEGV, &reporter, nullptr);
        sigaction(SIGBUS, &reporter, nullptr);
        // The call arms the guard over the reporter. The fault is on a thread with no guarded call.
        (void)guarded_call([] { std::thread([] { *static_cast<volatile char*>(fault_page) = 1; }).join(); });
        _exit(1);
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    munmap(page, bytes);
    REQUIRE(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 42);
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

// The next case starts this one in a process of its own. The suite skips it, because it ends its process.
TEST_CASE("test program: a signal after an ended subcase" * doctest::skip()) {
    SUBCASE("ended") {}
    std::raise(SIGTERM);
}

// The child is a new process and no fork. The long-test notice (test_notice.h) keeps a second thread in each
// case, and in a fork of a program with threads TSan does not give a raised signal to its handler.
// start_child sets the default action of SIGTERM in the child (POSIX_SPAWN_SETSIGDEF). TSan sets SA_SIGINFO on
// each handler, and a child on macOS inherits that flag with no such reset. doctest then restores the default
// action with the flag, and TSan takes it for a handler that does nothing.
TEST_CASE("test program: a signal after an ended subcase ends with the report of its case") {
    const auto output = caliper_test::unique_temp_path("caliper-signal-report");
    caliper_runner::ChildSpec spec;
    spec.program = caliper::executable_dir() + "/caliper_crash_guard_tests";
    spec.args = {"--no-skip", "--test-case=test program: a signal after an ended subcase"};
    spec.env = caliper_runner::current_environment();
    spec.output = output.string();
    if constexpr (kThreadSanitizer) {
        // The last check reads the reports of TSan from the child. TSan writes to stderr by default, and each of
        // these two variables can name a file in its place.
        for (auto& [name, value] : spec.env)
            if (name == "TSAN_OPTIONS" || name == "UBSAN_OPTIONS") value += ":log_path=stderr";
    }
    std::string error;
    const auto child = caliper_runner::start_child(spec, &error);
    REQUIRE_MESSAGE(child, error);
    std::int64_t code = 0;
    REQUIRE(child->wait(&code));
    std::ifstream file(output);
    const std::string text{std::istreambuf_iterator<char>(file), {}};
    std::filesystem::remove(output);
    INFO(text);
    REQUIRE(code == -SIGTERM);   // the negative number of the signal that ended the child
    CHECK(text.find("TEST CASE:  test program: a signal after an ended subcase") != std::string::npos);
    CHECK(text.find("SIGTERM") != std::string::npos);
    // The signal handler of doctest allocates memory for its report. TSan reports these calls and nothing else.
    const std::string warning = "WARNING: ThreadSanitizer: ";
    for (size_t at = 0; (at = text.find(warning, at)) != std::string::npos; at += warning.size())
        CHECK(text.substr(at + warning.size()).starts_with("signal-unsafe call inside of a signal"));
}

TEST_CASE("guard: a host-internal job that faults still takes the process down") {
    if (skip_deliberate_fault()) return;
    // JobSystem::submit() is the host's own path and stays unguarded on
    // purpose: a host bug must fail loudly, not become a failed job. A forked
    // child arms the guard (so its handlers are in place and chaining), then
    // faults in an unguarded job. Exit code 3 would mean the guard caught it.
    pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        if (FILE* sink = std::fopen("/dev/null", "w")) {
            dup2(fileno(sink), 1);
            dup2(fileno(sink), 2);
        }
        arm_child_guard();
        JobSystem js;
        uint64_t id = js.submit("host-internal", [](void*, const CaliperJobControl*) {
            volatile int* p = nullptr;
            *p = 1;
        }, nullptr);
        js.cancel_all_and_join(true);
        _exit(js.failed(id) ? 3 : 0);                // not reached
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status));
    CHECK(expected_termination_signal(status));
}
