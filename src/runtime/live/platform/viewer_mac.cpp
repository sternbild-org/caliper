#include "runtime/live/platform/viewer.h"

namespace caliper_live {

// All local producers use one PID namespace.
bool ambiguous_pid(const std::vector<SessionEntry>&, int32_t) { return false; }
}
