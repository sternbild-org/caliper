#include "protocol/base/machine_budget.h"

namespace caliper_host::machine_budget_detail {
std::optional<uint64_t> system_ram() { return std::nullopt; }
uint64_t physical_memory_bytes() { return system_ram().value_or(0); }
}  // namespace caliper_host::machine_budget_detail
