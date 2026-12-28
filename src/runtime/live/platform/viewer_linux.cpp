#include "runtime/live/platform/viewer.h"
#include "runtime/live/live_activity.h"

#include <algorithm>

namespace caliper_live {

// Linux has no App Nap activity to hold while a viewer is attached.
void* begin_viewer_activity(const char*) { return nullptr; }
void end_viewer_activity(void*) {}

// Two producers in different PID namespaces can have the same PID.
bool ambiguous_pid(const std::vector<SessionEntry>& sessions, int32_t pid) {
    return std::count_if(sessions.begin(), sessions.end(),
                         [pid](const SessionEntry& entry) { return entry.pid == pid; }) > 1;
}
}
