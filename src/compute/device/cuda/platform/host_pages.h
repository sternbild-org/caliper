#pragma once

#include <cstdint>
#include <string>

namespace caliper_producer_linux {

// Return pages suitable for device registration and their full extent.
// The caller releases the pages with free. Failure sets the optional error.
void* allocate_host_pages(uint64_t logical_bytes, uint64_t host_alignment, uint64_t generation,
                          uint64_t* extent, std::string* error);

}
