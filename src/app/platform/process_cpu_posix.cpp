// The frame trace samples process CPU time without shared state. A negative
// result means the kernel did not supply a sample.
#include "app/platform/desktop.h"

#include <sys/resource.h>

namespace caliper_host {
std::int64_t process_cpu_us() {
    struct rusage cpu{};
    if (getrusage(RUSAGE_SELF, &cpu) != 0) return -1;
    // timeval stores whole seconds and residual microseconds.
    return (cpu.ru_utime.tv_sec + cpu.ru_stime.tv_sec) * 1000000LL +
           cpu.ru_utime.tv_usec + cpu.ru_stime.tv_usec;
}
}  // namespace caliper_host
