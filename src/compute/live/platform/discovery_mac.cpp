#include "compute/live/platform/discovery.h"

namespace caliper_live {

bool version_2_runs(const std::string&, const SessionFile& record) {
    if (!pid_alive(record.pid)) return false;
    const uint64_t now = proc_start_us(record.pid);
    return !record.proc_start_us || !now || now == record.proc_start_us;
}

}  // namespace caliper_live
