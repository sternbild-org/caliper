#pragma once

#include "compute/live/live_source.h"

namespace caliper_live {
struct PendingSession {
    const std::string& root;
    const std::string& token;
    int32_t pid;
    bool alive;
};

enum class Probe { Attach, Retry };
bool pending_producer_alive(const PendingSession& session, Probe when);
bool ambiguous_pid(const std::vector<SessionEntry>& sessions, int32_t pid);
bool find_session(const std::string& root, const std::string& token, SessionEntry* out);
}
