#pragma once

#include "compute/live/live_source.h"

#include <cstdint>
#include <vector>

namespace caliper_live {
bool ambiguous_pid(const std::vector<SessionEntry>& sessions, int32_t pid);
}
