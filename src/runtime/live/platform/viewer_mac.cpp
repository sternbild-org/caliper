#include "runtime/live/platform/viewer.h"
#include "compute/live/live_shm.h"

namespace caliper_live {

bool pending_producer_alive(const PendingSession& session, Probe when) {
    // Attach can precede publication of the PID. Only a later probe can detect exit.
    if (when == Probe::Attach || !session.pid) return session.alive;
    return session.alive && pid_alive(session.pid);
}

// All local producers use one PID namespace.
bool ambiguous_pid(const std::vector<SessionEntry>&, int32_t) { return false; }
}
