// discovery.h: lists the shared-memory sessions of this host, and says which of them a viewer can take.
//
// The scan keeps no state, and the caller owns its result. The C interface in discovery.cpp keeps one
// data root string for each thread. Any thread can call these functions.
#pragma once

#include "caliper/live.h"   // CALIPER_LIVE_PROTOCOL_VERSION

#include <cstdint>
#include <string>
#include <vector>

namespace caliper_live {

// Session files: the live sessions under <root>/live. The call removes the
// files of dead ones. Also used by the picker and attach-by-pid.
struct SessionEntry {
    std::string path;
    std::string session;
    std::string script;
    int32_t     pid = 0;
    int32_t     protocol = 0;
    uint64_t    start_unix_ms = 0;
    int32_t     view_count = 0;
    int32_t     viewer_pid = 0;
    bool        viewed = false;     // a viewer has the session, with or without a visible PID
    std::vector<std::string> views; // view names, from the session file
    // A caliper.serve() stream (list_streams): its stream URL with the
    // session token, ws://127.0.0.1:<port>/v3/stream?token=..., which attaches
    // it (caliper_core_live_attach_url); "" for a shared-memory session.
    std::string stream_url;
    bool        control = false;    // a stream: its viewers may control the script
};
bool list_runs(const std::string& root, std::vector<SessionEntry>* out, std::string* err);

// What a listed session offers a viewer choosing one to attach to. One rule for
// caliper-viewer's picker and the Caliper app's session list (../../runtime/live/live_attach.h).
enum class SessionState {
    Running,        // alive, nobody attached: attach
    Viewed,         // another viewer holds it (one viewer per session)
    Incompatible    // written by another protocol version
};
inline SessionState session_state(const SessionEntry& e) {
    if (!e.stream_url.empty()) return SessionState::Running;   // listed only while its server listens
    if (e.protocol != (int32_t)CALIPER_LIVE_PROTOCOL_VERSION) return SessionState::Incompatible;
    if (e.viewed || e.viewer_pid) return SessionState::Viewed;
    return SessionState::Running;
}
inline bool can_attach(const SessionEntry& e) {
    return session_state(e) == SessionState::Running;
}

}  // namespace caliper_live
