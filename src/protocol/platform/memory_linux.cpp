#include "protocol/base/machine_budget.h"
#include <sys/sysinfo.h>
#include <unistd.h>

namespace caliper_host::machine_budget_detail {
std::optional<uint64_t> system_ram() {
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long page = sysconf(_SC_PAGE_SIZE);
    uint64_t host_ram = 0;
    if (pages > 0 && page > 0) {
        const uint64_t p = static_cast<uint64_t>(pages);
        const uint64_t s = static_cast<uint64_t>(page);
        if (p <= std::numeric_limits<uint64_t>::max() / s) host_ram = p * s;
    }
    return linux_ram_capacity(host_ram, read_small_file);
}

uint64_t physical_memory_bytes() {
    struct sysinfo info {};
    if (::sysinfo(&info) != 0) return 0;
    return static_cast<uint64_t>(info.totalram) * info.mem_unit;
}
}  // namespace caliper_host::machine_budget_detail
