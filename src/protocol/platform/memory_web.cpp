// Browsers expose no native RAM or GPU capacity. The caller owns the result.
// Only explicit overrides supply values. There is no shared mutable state.
#include "protocol/base/machine_budget.h"

namespace caliper_host::machine_budget_detail {
std::optional<uint64_t> system_ram() { return std::nullopt; }
void device_memory(MachineMemory& memory, int, uint64_t override_bytes) {
    memory.cuda_total_bytes = override_bytes;
}
}  // namespace caliper_host::machine_budget_detail
