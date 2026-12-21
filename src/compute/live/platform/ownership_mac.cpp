#include "compute/live/live_shm.h"
#include <libproc.h>

namespace caliper_live {

uint64_t now_ns() {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}
// Darwin discovery records use the original epoch-based process start time.
uint64_t proc_start_us(int32_t pid) {
    struct proc_bsdinfo bi{};
    if (pid <= 0 || proc_pidinfo((pid_t)pid, PROC_PIDTBSDINFO, 0, &bi, (int)sizeof bi) != (int)sizeof bi)
        return 0;
    return (uint64_t)bi.pbi_start_tvsec * 1000000ull + (uint64_t)bi.pbi_start_tvusec;
}

// The Mac session record uses process identity. It cannot verify a Linux lock.
bool supports_record_lock() { return false; }

struct SessionDirectoryLock::Guard {};
SessionDirectoryLock::SessionDirectoryLock(const std::string&, bool) {}
SessionDirectoryLock::~SessionDirectoryLock() = default;
SessionDirectoryLock::operator bool() const { return true; }

}  // namespace caliper_live
