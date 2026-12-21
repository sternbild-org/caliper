// Apply cgroup limits to host RAM. The caller owns the result. A missing
// cap leaves host RAM intact. The default device probe is thread-safe.
#include "protocol/base/machine_budget.h"
#include "protocol/base/cuda_driver.h"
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

void device_memory(MachineMemory& memory, int ordinal, uint64_t override_bytes) {
    // An override replaces the capacity but cannot change memory ownership.
    const auto cuda = ordinal == 0 ? cudadrv::default_device_probe() : cudadrv::query_device(ordinal);
    memory.cuda_shared_physical_memory = cuda.shared_physical_memory;
    memory.cuda_total_bytes = override_bytes ? override_bytes : cuda.total_bytes;
}
}  // namespace caliper_host::machine_budget_detail
