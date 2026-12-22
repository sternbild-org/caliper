#include "protocol/base/machine_budget.h"
#include <sys/sysctl.h>

namespace caliper_host::machine_budget_detail {
std::optional<uint64_t> system_ram() {
    uint64_t bytes = 0;
    size_t len = sizeof(bytes);
    if (sysctlbyname("hw.memsize", &bytes, &len, nullptr, 0) != 0 || !bytes) return std::nullopt;
    return bytes;
}

uint64_t physical_memory_bytes() { return system_ram().value_or(0); }
}  // namespace caliper_host::machine_budget_detail
