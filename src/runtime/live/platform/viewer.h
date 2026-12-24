#pragma once

#include "compute/live/live_source.h"

#include <functional>

namespace caliper_live {
struct PendingSession {
    const std::string& root;
    const std::string& token;
    int32_t& pid;
    std::function<bool()>& exited;
};

bool watch_pending(PendingSession session, std::string& error);
bool pending_producer_alive(const PendingSession& session);
bool ambiguous_pid(const std::vector<SessionEntry>& sessions, int32_t pid);
bool find_session(const std::string& root, const std::string& token, SessionEntry* out);
}
