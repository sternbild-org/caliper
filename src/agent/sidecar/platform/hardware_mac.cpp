#include "agent/sidecar/platform/hardware.h"
#include <cstdint>

#include <sys/sysctl.h>

namespace caliper_builder::agent {
std::string hardware() {
    char brand[256] = {};
    std::size_t size = sizeof brand;
    sysctlbyname("machdep.cpu.brand_string", brand, &size, nullptr, 0);
    std::uint64_t bytes = 0;
    size = sizeof bytes;
    sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0);
    // The report prints whole binary gigabytes, including zero for an unavailable reading.
    return std::string(brand) + ", " + std::to_string(bytes >> 30) + " GB";
}
}
