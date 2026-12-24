#include "agent/sidecar/platform/hardware.h"
#include "protocol/base/machine_budget.h"

#include <sys/sysctl.h>

namespace caliper_builder::agent {
std::string hardware() {
    char brand[256] = {};
    std::size_t size = sizeof brand;
    sysctlbyname("machdep.cpu.brand_string", brand, &size, nullptr, 0);
    const auto bytes = caliper_host::machine_budget_detail::system_ram().value_or(0);
    // The report prints whole binary gigabytes, including zero for an unavailable reading.
    return std::string(brand) + ", " + std::to_string(bytes >> 30) + " GB";
}
}
