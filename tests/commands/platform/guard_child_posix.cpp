// caliper_guard_child: a host process that ends with a fault on a thread with no guarded call.
// test_guard_posix.cpp starts it and reads how it ended. It is a program of its own, because a fork
// of the test program copies each lock that another thread holds at that moment, and the copy has no
// thread that can release it. The first argument picks the fault:
//   host-job   an unguarded background job faults, and the default action is below the guard
//   embedder   a thread faults, and the crash reporter of an embedder is below the guard. The exit
//              code is 42 when the reporter gets the address of the fault, and 43 for another address
#include "core/jobs/job_system.h"
#include "core/platform/crash_guard.h"

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>

#include <sys/mman.h>
#include <unistd.h>

using namespace caliper_host;

namespace {

bool handle_memory_faults(const struct sigaction& action) {
    return sigaction(SIGSEGV, &action, nullptr) == 0 && sigaction(SIGBUS, &action, nullptr) == 0;
}

int fault_in_host_job() {
    // A sanitizer installs its own fault handlers at the program start. Put the default action below
    // the guard, thus the kernel reports the fault to the parent.
    struct sigaction action {};
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    if (!handle_memory_faults(action)) return EXIT_FAILURE;  // The parent requires termination by signal.
    (void)guarded_call([] {});  // The first call installs the handlers of the guard.

    JobSystem js;
    const uint64_t id = js.submit("host-internal", [](void*, const CaliperJobControl*) {
        volatile int* p = nullptr;
        *p = 1;
    }, nullptr);
    js.cancel_all_and_join(true);
    return js.failed(id) ? 3 : 0;  // not reached
}

char* fault_page = nullptr;

int fault_below_embedder_reporter() {
    void* page = mmap(nullptr, size_t(sysconf(_SC_PAGESIZE)), PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (page == MAP_FAILED) return EXIT_FAILURE;
    fault_page = static_cast<char*>(page);
    (void)guarded_call([] {});  // The reporter displaces a guard that is in place.
    struct sigaction reporter {};
    reporter.sa_flags = SA_SIGINFO;
    reporter.sa_sigaction = [](int, siginfo_t* info, void*) { _exit(info->si_addr == fault_page ? 42 : 43); };
    sigemptyset(&reporter.sa_mask);
    if (!handle_memory_faults(reporter)) return EXIT_FAILURE;
    // The call arms the guard over the reporter. The fault is on a thread with no guarded call.
    (void)guarded_call([] { std::thread([] { *static_cast<volatile char*>(fault_page) = 1; }).join(); });
    return EXIT_FAILURE;  // not reached
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "host-job") == 0) return fault_in_host_job();
    if (argc == 2 && std::strcmp(argv[1], "embedder") == 0) return fault_below_embedder_reporter();
    return EXIT_FAILURE;
}
