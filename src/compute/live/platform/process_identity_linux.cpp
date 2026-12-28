#include "compute/live/platform/process_identity_linux.h"
#include "compute/live/live_shm.h"

namespace caliper_live {

uint64_t proc_start_us(int32_t pid) {
    if (pid <= 0) return 0;
    static const long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) return 0;
    // A proc mount can use a parent PID namespace. The self link still
    // identifies the caller when its local PID differs from the procfs PID.
    const std::string path = pid == getpid() ? "/proc/self/stat" : "/proc/" + std::to_string(pid) + "/stat";
    const uint64_t ticks = proc_stat_start_ticks(read_proc_file(path));
    return ticks / hz * 1000000ull + ticks % hz * 1000000ull / hz;
}

}  // namespace caliper_live
