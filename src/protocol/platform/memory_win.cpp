#include "protocol/base/machine_budget.h"
#include <windows.h>

namespace caliper_host::machine_budget_detail {
std::optional<uint64_t> system_ram() {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms) || !ms.ullTotalPhys) return std::nullopt;
    return ms.ullTotalPhys;
}

uint64_t physical_memory_bytes() { return system_ram().value_or(0); }
}  // namespace caliper_host::machine_budget_detail
