#include "compute/live/platform/discovery.h"

namespace caliper_live {

// The producer holds a lock on its record.
bool version_2_runs(const std::string& path, const SessionFile&) { return lock_state(path) == LockState::Held; }

}  // namespace caliper_live
