#include "compute/device/cuda/platform/host_pages.h"

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <limits>

namespace caliper_producer_linux {

void* allocate_host_pages(uint64_t logical_bytes, uint64_t host_alignment, uint64_t generation,
                          uint64_t* extent, std::string* error) {
    const long page = sysconf(_SC_PAGESIZE);
    // Registration needs whole pages. The alignment mask works only for powers of two.
    if (!logical_bytes || !host_alignment || (host_alignment & (host_alignment - 1)) ||
        page <= 0 || (page & (page - 1))) {
        if (error) *error = "The CUDA host allocation size or alignment is invalid.";
        return nullptr;
    }
    const uint64_t alignment = std::max(host_alignment, static_cast<uint64_t>(page));
    const uint64_t mask = alignment - 1;
    // Generation zero marks wraparound. Rounding must fit the host address space.
    if (!generation || alignment > std::numeric_limits<size_t>::max() ||
        logical_bytes > std::numeric_limits<size_t>::max() - mask) {
        if (error) *error = "The CUDA host allocation exceeds the address range.";
        return nullptr;
    }
    *extent = (logical_bytes + mask) & ~mask;
    void* host = nullptr;
    if (posix_memalign(&host, static_cast<size_t>(alignment), static_cast<size_t>(*extent)) != 0) {
        if (error) *error = "The CUDA host allocation failed.";
        return nullptr;
    }
    return host;
}

}
