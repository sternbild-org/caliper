#include "runtime/live/platform/viewer.h"
#include "protocol/base/process_exit_mac.h"

#include <cstring>

namespace caliper_live {

bool watch_pending(PendingSession session, std::string& error) {
    if (!session.pid) {
        SessionEntry entry;
        if (!find_session(session.root, session.token, &entry) || !entry.pid) return true;
        session.pid = entry.pid;
    }
    session.exited = caliper::watch_exit(session.pid);
    if (session.exited) return true;
    error = "Cannot watch the producer process: " + std::string(std::strerror(errno));
    return false;
}

bool pending_producer_alive(const PendingSession& session) {
    return !session.exited || !session.exited();
}

// All local producers use one PID namespace.
bool ambiguous_pid(const std::vector<SessionEntry>&, int32_t) { return false; }
}
