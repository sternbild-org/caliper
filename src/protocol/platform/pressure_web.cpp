// Browsers expose no host pressure source. The override still controls the
// level. No worker or shared resource needs cleanup.
#include "protocol/base/memory_pressure.h"

namespace caliper_host {
MemoryPressureLevel pressure_detail::system_pressure() { return MemoryPressureLevel::kNormal; }

MemoryPressureMonitor::MemoryPressureMonitor() {
    state_->level.store(static_cast<int>(current_memory_pressure_level()), std::memory_order_release);
}

MemoryPressureLevel MemoryPressureMonitor::read_source() { return current_memory_pressure_level(); }
void MemoryPressureMonitor::stop_platform_source() {}
}  // namespace caliper_host
