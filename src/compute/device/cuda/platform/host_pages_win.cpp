#include "compute/device/cuda/platform/host_pages.h"

namespace caliper_producer_linux {

void* allocate_host_pages(uint64_t, uint64_t, uint64_t, uint64_t*, std::string* error) {
    // This producer registers POSIX pages. Windows can still use imported segments.
    if (error) *error = "Registered producer storage requires Linux.";
    return nullptr;
}

}
