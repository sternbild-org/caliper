// discovery.cpp: the sessions of this host (caliper_live_list_sessions).
//
// Discovery reads the session files in <root>/live. The lock of a token file is the proof
// that its producer lives. The files of a dead producer go when the list finds them.
#include "caliper/live.h"
#include "compute/live/live_run_reclamation.h"
#include "compute/live/live_shm.h"
#include "compute/live/live_source.h"
#include "compute/live/platform/discovery.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>

namespace caliper_live {
namespace {

bool ends_with(const std::string& s, const std::string& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

}  // namespace

bool list_runs(const std::string& root, std::vector<SessionEntry>* out, std::string* err) {
    out->clear();
    const std::string dir = sessions_dir(root);
    DIR* d = opendir(dir.c_str());
    if (!d) {
        if (errno == ENOENT) return true;   // nobody ever opened a session here
        if (err) *err = "opendir('" + dir + "'): " + std::strerror(errno);
        return false;
    }
    std::vector<std::string> names;
    while (dirent* de = readdir(d)) names.emplace_back(de->d_name);
    closedir(d);
    const std::string new_token = std::string(kTokenSuffix) + kNewSuffix;
    for (const auto& n : names) {
        std::string path = dir + "/" + n;
        SessionFile f;
        // Only version 3 makes files with this prefix and these suffixes.
        const bool prefix = n.compare(0, std::strlen(kSessionPrefix), kSessionPrefix) == 0;
        if (prefix && ends_with(n, new_token)) {
            clean_new_token(path);
            continue;
        }
        if (prefix && ends_with(n, kTokenSuffix)) {
            const std::string stem = path.substr(0, path.size() - std::strlen(kTokenSuffix));
            const SessionPaths paths{path, stem + ".sock", stem + kRecordSuffix};
            const LockState owner = lock_state(path);
            if (owner == LockState::Free) clean_session(paths);
            // A session can have no record, and the list then does not show it.
            if (owner != LockState::Held || !read_session_file(paths.record, &f)) continue;
            path = paths.record;
        } else if (!ends_with(n, kRecordSuffix) || !read_session_file(path, &f) || f.protocol >= 3 ||
                   !version_2_runs(path, f)) {
            continue;
        }
        SessionEntry e;
        e.path = path;
        e.session = f.session;
        e.script = f.script;
        e.pid = f.pid;
        e.protocol = f.protocol;
        e.start_unix_ms = f.start_unix_ms;
        e.view_count = (int32_t)f.views.size();
        e.views = f.views;
        e.viewed = f.viewed;
        e.viewer_pid = f.viewer_pid;
        out->push_back(std::move(e));
    }
    std::sort(out->begin(), out->end(), [](const SessionEntry& a, const SessionEntry& b) {
        return a.start_unix_ms != b.start_unix_ms ? a.start_unix_ms > b.start_unix_ms : a.pid > b.pid;
    });
    return true;
}

}  // namespace caliper_live

// ---------------------------------------------------------------------------
// C ABI: discovery
// ---------------------------------------------------------------------------
extern "C" const char* caliper_live_data_root(void) {
    static thread_local std::string s;
    s = caliper_live::data_root(nullptr);
    return s.c_str();
}

extern "C" int caliper_live_list_sessions_in(const char* root, CaliperLiveSessionInfo* out, int cap) {
    using namespace caliper_live;
    if (cap < 0 || (cap > 0 && !out)) {
        LiveError::set("live_list_sessions: null out with cap > 0");
        return -1;
    }
    for (int i = 0; i < cap; ++i)
        if (out[i].struct_size < sizeof(CaliperLiveSessionInfo)) {
            LiveError::set("live_list_sessions: short CaliperLiveSessionInfo");
            return -1;
        }
    std::vector<SessionEntry> v;
    std::string err;
    if (!list_runs(caliper_live::data_root(root), &v, &err)) {
        LiveError::set("live_list_sessions: " + err);
        return -1;
    }
    for (int i = 0; i < cap && i < (int)v.size(); ++i) {
        const SessionEntry& e = v[(size_t)i];
        CaliperLiveSessionInfo& o = out[i];
        const size_t sz = o.struct_size;
        o = CaliperLiveSessionInfo{};
        o.struct_size = sz;
        o.pid = e.pid;
        o.alive = 1;
        o.view_count = e.view_count;
        o.protocol = e.protocol;
        o.start_unix_ms = e.start_unix_ms;
        o.viewer_pid = e.viewer_pid;
        o.compatible = e.protocol == (int32_t)CALIPER_LIVE_PROTOCOL_VERSION ? 1 : 0;
        std::snprintf(o.session, sizeof o.session, "%s", e.session.c_str());
        std::snprintf(o.script, sizeof o.script, "%s", e.script.c_str());
        std::snprintf(o.path, sizeof o.path, "%s", e.path.c_str());
    }
    LiveError::clear();
    return (int)v.size();
}

extern "C" int caliper_live_list_sessions(CaliperLiveSessionInfo* out, int cap) {
    return caliper_live_list_sessions_in(nullptr, out, cap);
}
