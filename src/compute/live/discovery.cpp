#include "compute/live/platform/discovery.h"
#include "compute/live/platform/publication.h"

namespace caliper_live {
CtlPeek peek_ctl(int fd, const struct stat& st, const std::string& session) {
    CtlPeek r;
    const uint64_t len = ctl_bytes();
    const bool full = shm_size_ok(st, len);
    if (!inspect_control(st, full)) return r;
    const size_t map_len = full ? (size_t)len : sizeof(r.magic);
    void* p = mmap(nullptr, map_len, PROT_READ, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) return r;
    const auto* c = static_cast<const CaliperLiveControl*>(p);
    r.inspected = true;
    r.magic = load_acquire(&c->magic);
    // Shared structs are append-only, so a control of another protocol version
    // with the same table shape has its PID and its rows in the same positions.
    if (full && r.magic == CALIPER_LIVE_CTL_MAGIC &&
        c->struct_size >= sizeof(CaliperLiveControl) && c->struct_size <= len &&
        c->entry_size == sizeof(CaliperLiveViewEntry) &&
        c->max_views == CALIPER_LIVE_MAX_VIEWS && c->client_pid > 0 &&
        cstr(c->session, sizeof c->session) == session) {
        r.any_version_pid = c->client_pid;
        r.version = c->version;
        r.ok = c->version == CALIPER_LIVE_PROTOCOL_VERSION;
        r.client_pid = r.ok ? c->client_pid : 0;
        r.start_ms = c->start_unix_ms;
        r.state = load_acquire(&c->state);
        r.viewer_pid = load_acquire(&c->viewer_pid);
        const uint64_t hb = load_acquire(&c->viewer_heartbeat_ns);
        const uint64_t now = now_ns();
        r.heartbeat_age_ns = hb == 0 ? UINT64_MAX : (now > hb ? now - hb : 0);
        // An interrupted add can leave the name in a free row under an odd
        // generation. Include it for cleanup, never in the live view count.
        const bool editing = load_acquire(&c->generation) & 1;
        for (const auto& e : c->views) {
            if (e.state != CALIPER_LIVE_ENTRY_ACTIVE && !editing) continue;
            const std::string name = cstr(e.segment, sizeof e.segment);
            if (e.view_id > 0 && e.view_id <= kMaxViewId && name == seg_name(session, e.view_id)) {
                r.segments.push_back(name);
                if (e.state == CALIPER_LIVE_ENTRY_ACTIVE) ++r.views;
            }
        }
    }
    munmap(p, map_len);
    return r;
}

CtlPeek peek_ctl(const std::string& session) {
    const int fd = shm_open(ctl_name(session).c_str(), kPeekFlags, 0);
    CtlPeek result;
    if (fd < 0) {
        result.missing = errno == ENOENT;
        return result;
    }
    struct stat st{};
    if (fstat(fd, &st) == 0 && st.st_uid == getuid()) {
        result = peek_ctl(fd, st, session);
        inspect_locks(fd, st, result);
    }
    close(fd);
    return result;
}


bool reclaim_ended_session(const std::string& session, int32_t pid) {
    const CtlPeek ctl = peek_ctl(session);
    if (ctl.any_version_pid != pid) return true;
    // The control names its producer and its views, thus no session file is necessary.
    SessionFile ended;
    ended.session = session;
    ended.pid = pid;
    ended.protocol = (int32_t)ctl.version;
    ended.start_unix_ms = ctl.start_ms;
    return reclaim_shm_session(session, &ended, true);
}

void reclaim(const std::string& path, const SessionFile& f, const struct stat& identity) {
    const SessionDirectoryLock lock(path, /*wait=*/false);
    if (!lock || !session_file_matches(path, identity)) return;
    if (reclaim_shm_session(f.session, &f) && session_file_matches(path, identity))
        unlink(path.c_str());
}

void remove_stale_temp(const std::string& path, const std::string& name, size_t suffix) {
    const char* first = name.data() + suffix;
    const char* last = name.data() + name.size();
    int32_t writer = 0;
    const auto parsed = std::from_chars(first, last, writer);
    if (parsed.ec != std::errc{} || writer <= 0) return;
    if (!stale_temp(writer, parsed.ptr, last)) return;
    const SessionDirectoryLock lock(path, /*wait=*/false);
    struct stat st{};
    if (lock && lstat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == getuid() &&
        session_file_matches(path, st))
        unlink(path.c_str());
}

// An old record can outlive its control or name a view that another writer owns.
// Check the view itself before unlink, including when a previous cleanup stopped.
//
// With a control (ctl), the caller has proof that the control's producer is
// dead. On Linux a producer links only complete objects, and the control
// outlives its views. An object that is not a complete view of that producer is
// thus not its property: it stays, and it does not hold the cleanup back.
// On Apple a name exists before its content, so an unproven object stops the
// cleanup and the control stays for a later attempt.
bool reclaim_view(const std::string& session, const std::string& name, int32_t pid,
                  const CtlPeek* ctl) {
    const bool foreign = allow_foreign_view(ctl);
    const std::string prefix = seg_prefix(session) + "v";
    if (name.compare(0, prefix.size(), prefix) != 0) return true;
    uint64_t id = 0;
    const char* end = name.data() + name.size();
    const auto parsed = std::from_chars(name.data() + prefix.size(), end, id);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !id || id > kMaxViewId ||
        name != seg_name(session, id)) return true;

    const int fd = shm_open(name.c_str(), kPeekFlags, 0);
    // A link, a FIFO without a writer or an object of another mode is not a view.
    if (fd < 0)
        return errno == ENOENT || (foreign && (errno == EACCES || errno == ELOOP || errno == ENXIO));
    struct stat st{};
    if (fstat(fd, &st) != 0) { close(fd); return false; }
    if (st.st_uid != getuid() || st.st_size < (off_t)sizeof(CaliperLiveSegmentHeader) ||
        !shm_size_ok(st, st.st_size)) {
        close(fd);
        return foreign;
    }
    void* p = mmap(nullptr, sizeof(CaliperLiveSegmentHeader), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return false;
    const auto* h = static_cast<const CaliperLiveSegmentHeader*>(p);
    const bool owned = h->magic == CALIPER_LIVE_SEG_MAGIC && view_owner(h, ctl, pid, st) &&
                       h->struct_size >= sizeof(*h) && h->segment_bytes == (uint64_t)st.st_size &&
                       h->view_id == id && h->writer_pid > 0;
    // A legacy Darwin record can pair an empty control with an empty view.
    const bool empty = ctl && !ctl->magic && !h->magic && !h->writer_pid && !h->view_id;
    auto mapping = own_mapping(p, sizeof(*h));
    if (!owned && !empty) return foreign;

    if (!ctl) {
        const int current = shm_open(ctl_name(session).c_str(), kPeekFlags, 0);
        if (current >= 0) { close(current); return false; }
        if (errno != ENOENT) return false;
    }
    return unlink_view_mapping(name, st);
}

bool control_is_current(const std::string& session, const struct stat& identity,
                        const CtlPeek& before) {
    const int fd = shm_open(ctl_name(session).c_str(), kPeekFlags, 0);
    if (fd < 0) return false;
    struct stat current{};
    bool matches = fstat(fd, &current) == 0 && same_file(identity, current);
    if (matches) matches = same_control(fd, session, identity, current, before);
    close(fd);
    return matches;
}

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
    const SessionHost host;
    for (const auto& n : names) {
        const std::string path = dir + "/" + n;
        if (n.size() < 6 || n.compare(n.size() - 5, 5, ".json") != 0) {
            const size_t tmp = n.rfind(".json.tmp.");
            if (tmp != std::string::npos) remove_stale_temp(path, n, tmp + 10);
            continue;
        }
        SessionFile f;
        struct stat identity{};
        if (!read_session_file(path, &f, &identity)) continue;
        SessionEntry e;
        e.path = path;
        e.session = f.session;
        e.script = f.script;
        e.pid = f.pid;
        e.protocol = f.protocol;
        e.start_unix_ms = f.start_unix_ms;
        e.view_count = (int32_t)f.views.size();
        e.views = f.views;
        if (!host.describe(path, f, identity, e)) continue;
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
    e->alive = true;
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
        o.alive = e.alive ? 1 : 0;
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
