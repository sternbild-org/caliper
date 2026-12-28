// discovery.cpp: the sessions and the streams of this host (caliper_live_list_sessions).
//
// Discovery reads the session files in <root>/live. The lock of a token file is the proof
// that its producer lives. The files of a dead producer go when the list finds them.
#include "caliper/live.h"
#include "compute/live/live_socket.h"
#include "compute/live/live_source.h"
#include "compute/live/platform/discovery.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace caliper_live {
namespace {

bool ends_with(const std::string& s, const std::string& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// Remove the files of a producer that died. The list runs on the frame thread, so it
// leaves them to the next call when another process has the folder lock.
void clean_session(const SessionPaths& paths) {
    const SessionDirectoryLock lock(paths.token, /*wait=*/false);
    // The owner can have changed since the first look. No new owner comes under this lock.
    if (!lock || lock_state(paths.token) != LockState::Free) return;
    remove_session_files(paths);
    unlink(paths.token.c_str());
}

// A producer makes this file under the folder lock, so an owner that is gone left it.
void clean_new_token(const std::string& path) {
    const SessionDirectoryLock lock(path, /*wait=*/false);
    if (lock) unlink(path.c_str());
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

namespace {

// Read an owner-only regular file. The open descriptor stays tied to the
// record across replacement and until any cleanup finishes.
bool read_stream_file(int directory, const std::string& name, const std::string& path,
                      const StreamHost& host, bool temporary, SessionEntry* e) {
    auto private_record = [](const struct stat& st) {
        constexpr off_t kMaxBytes = 64 * 1024;
        return S_ISREG(st.st_mode) && st.st_uid == getuid() && (st.st_mode & 077) == 0 &&
               st.st_size > 0 && st.st_size <= kMaxBytes;
    };
    struct stat ls{};
    if (fstatat(directory, name.c_str(), &ls, AT_SYMLINK_NOFOLLOW) != 0 || !private_record(ls))
        return false;
    const int flags = O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
    const StreamRecord record(directory, name, flags);
    const int fd = record.get();
    if (fd < 0) return false;
    struct stat st{};
    const bool valid = fstat(fd, &st) == 0 && same_file(ls, st) && private_record(st);
    std::string text(valid ? (size_t)st.st_size : 0, '\0');
    size_t offset = 0;
    while (offset < text.size()) {
        const ssize_t n = read(fd, text.data() + offset, text.size() - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        offset += (size_t)n;
    }
    if (!valid || offset != text.size()) return false;
    caliper_net::Json j;
    std::string err;
    if (!caliper_net::Json::parse(text.data(), text.size(), &j, &err) || !j.is_object()) return false;
    auto str = [&](const char* k) -> std::string {
        const caliper_net::Json* v = j.find(k);
        return v && v->is_string() ? v->as_string() : std::string();
    };
    auto u64 = [&](const char* k) -> uint64_t {
        const caliper_net::Json* v = j.find(k);
        uint64_t x = 0;
        return v && v->get_u64(&x) ? x : 0;
    };
    if (!host.accepts(u64("version"), str("boot_id"), u64("net_ns"))) return false;
    const uint64_t pid = u64("pid"), port = u64("port");
    const std::string url = str("stream_url");
    const std::string session = str("session");
    if (pid == 0 || pid > INT32_MAX || port == 0 || port > 65535 || session.empty() || session.size() > 128) return false;
    // Written on this machine: a data folder shared with another machine
    // holds its files too, whose pids and ports mean nothing here.
    if (str("host") != host.name) return false;
    // A stream on loopback at its own port, nothing else: the token is only
    // ever sent to 127.0.0.1.
    const std::string want = "ws://127.0.0.1:" + std::to_string(port) + "/v3/stream?token=";
    if (url.compare(0, want.size(), want) != 0 || url.size() == want.size() ||
        url.find_first_of("&#/ ", want.size()) != std::string::npos)
        return false;
    const uint64_t start_ms = u64("start_unix_ms");
    if (!record.live(directory, name, st, temporary, static_cast<int32_t>(pid), start_ms)) return false;
    e->path = path;
    e->session = session;
    e->script = str("script");
    e->pid = (int32_t)pid;
    e->protocol = (int32_t)CALIPER_LIVE_PROTOCOL_VERSION;
    e->start_unix_ms = start_ms;
    e->stream_url = url;
    const caliper_net::Json* c = j.find("control");
    e->control = c && c->is_bool() && c->as_bool();
    if (const caliper_net::Json* v = j.find("views"); v && v->is_array())
        for (const caliper_net::Json& x : v->items())
            if (x.is_string() && e->views.size() < 256) e->views.push_back(x.as_string());
    e->view_count = (int32_t)e->views.size();
    return true;
}

}  // namespace

bool list_streams(const std::string& root, std::vector<SessionEntry>* out, std::string* err) {
    out->clear();
    const std::string dir = streams_dir(root);
    DIR* d = opendir(dir.c_str());
    if (!d) {
        if (errno == ENOENT) return true;   // no script has served here
        if (err) *err = "opendir('" + dir + "'): " + std::strerror(errno);
        return false;
    }
    std::vector<std::string> names;
    while (dirent* de = readdir(d)) names.emplace_back(de->d_name);
    const int directory = dirfd(d);
    char host_buf[256] = {0};
    gethostname(host_buf, sizeof host_buf - 1);
    StreamHost host{host_buf};
    for (const auto& n : names) {
        bool temporary = false;
        if (!host.candidate(directory, n, temporary)) continue;
        if (!temporary && (n.size() < 6 || n.compare(n.size() - 5, 5, ".json") != 0)) continue;
        SessionEntry e;
        if (read_stream_file(directory, n, dir + "/" + n, host, temporary, &e)) out->push_back(std::move(e));
    }
    closedir(d);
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
        live_err() = "live_list_sessions: null out with cap > 0";
        return -1;
    }
    for (int i = 0; i < cap; ++i)
        if (out[i].struct_size < sizeof(CaliperLiveSessionInfo)) {
            live_err() = "live_list_sessions: short CaliperLiveSessionInfo";
            return -1;
        }
    std::vector<SessionEntry> v;
    std::string err;
    if (!list_runs(caliper_live::data_root(root), &v, &err)) {
        live_err() = "live_list_sessions: " + err;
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
    live_err().clear();
    return (int)v.size();
}

extern "C" int caliper_live_list_sessions(CaliperLiveSessionInfo* out, int cap) {
    return caliper_live_list_sessions_in(nullptr, out, cap);
}
