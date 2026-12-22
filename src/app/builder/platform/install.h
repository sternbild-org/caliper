#pragma once
#include <cstdint>

namespace caliper_host {
// Stop the helper and its children. The worker still owns the wait and exit status.
void end_child(std::int64_t pid);
}
