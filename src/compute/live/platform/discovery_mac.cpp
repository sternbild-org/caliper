#include "compute/live/platform/discovery.h"

namespace caliper_live {
const int kPeekFlags = O_RDONLY;

bool inspect_control(const struct stat& st, bool) {
    // A control can stop at the magic word if the writer exits during creation.
    return st.st_size >= static_cast<off_t>(sizeof(CtlPeek::magic));
}

void inspect_locks(int, const struct stat&, CtlPeek&) {}  // The heartbeat identifies readers.

bool same_control(int fd, const std::string& session, const struct stat& identity,
                  const struct stat& current, const CtlPeek& before) {
    // Darwin returns inode zero for POSIX shm. Check the control owner again.
    const CtlPeek now = peek_ctl(fd, current, session);
    return current.st_size == identity.st_size && now.inspected == before.inspected &&
              now.magic == before.magic && now.version == before.version &&
              now.any_version_pid == before.any_version_pid && now.start_ms == before.start_ms;
}

bool stale_temp(int32_t writer, const char* suffix, const char* last) {
    return suffix == last && !pid_alive(writer);
}

bool allow_foreign_view(const CtlPeek*) { return false; }

bool view_owner(const CaliperLiveSegmentHeader* h, const CtlPeek* ctl, int32_t pid, const struct stat&) {
    // A dead Apple session of another protocol version stays reclaimable. Its
    // views carry that version, and the caller gives the PID of their writer.
    const bool version_ok = ctl && ctl->any_version_pid > 0 ? h->version == ctl->version :
                            h->version == CALIPER_LIVE_PROTOCOL_VERSION || pid != 0;
    const bool writer_ok = pid ? h->writer_pid == pid : !pid_alive(h->writer_pid);
    return version_ok && writer_ok;
}

bool same_process(const SessionFile& f) {
    if (!pid_alive(f.pid)) return false;
    if (!f.proc_start_us) return true;
    const uint64_t now = proc_start_us(f.pid);
    return now == 0 || now == f.proc_start_us;
}
bool reclaim_orphan_view(const std::string& session, const std::string& name) {
    // A new client owns the control, but a collision alone does not prove
    // that the previous view writer died. Check the writer in the header.
    const CtlPeek ctl = peek_ctl(session);
    return ctl.ok && ctl.client_pid == getpid() && reclaim_view(session, name, 0, &ctl);
}
// Darwin has one PID namespace and no file locks on POSIX shared memory, so
// the PID in the control is the proof of life there.
bool reclaim_shm_session(const std::string& session, const SessionFile* stale, bool) {
    const std::string name = ctl_name(session);
    const int fd = shm_open(name.c_str(), kPeekFlags, 0);
    if (fd < 0) {
        if (errno != ENOENT) return false;
        // Older Darwin listers removed the control first. Finish only the
        // views that still identify the dead writer from this record.
        if (stale) {
            for (const auto& segment : stale->segments)
                if (!reclaim_view(session, segment, stale->pid, nullptr)) return false;
        }
        return true;
    }
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_uid != getuid()) { close(fd); return false; }
    const CtlPeek ctl = peek_ctl(fd, st, session);
    if (stale && ctl.any_version_pid > 0 &&
        (ctl.any_version_pid != stale->pid || ctl.start_ms != stale->start_unix_ms ||
         ctl.version != (uint32_t)stale->protocol)) {
        close(fd);
        return true;   // Only the obsolete record belongs to this cleanup.
    }
    // A control of another version needs the same table shape to identify its
    // producer and views. An initialized control of unknown layout stays.
    const bool dead = ctl.any_version_pid > 0 && (stale || !pid_alive(ctl.any_version_pid));
    const bool reclaimable = dead || (ctl.inspected && ctl.magic == 0) || st.st_size == 0;
    if (!reclaimable || !control_is_current(session, st, ctl)) { close(fd); return false; }

    bool complete = true;
    std::vector<std::string> names = ctl.segments;
    if (stale) names.insert(names.end(), stale->segments.begin(), stale->segments.end());
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    for (const auto& segment : names)
        if (!reclaim_view(session, segment, stale ? stale->pid : ctl.any_version_pid, &ctl)) complete = false;
    // Keep the control and record for a later listing on any incomplete step.
    complete = complete && control_is_current(session, st, ctl) &&
               (shm_unlink(name.c_str()) == 0 || errno == ENOENT);
    close(fd);
    return complete;
}

SessionHost::SessionHost() = default;

bool SessionHost::describe(const std::string& path, const SessionFile& f, const struct stat& identity,
                           SessionEntry& e) const {
    const bool live = same_process(f);
    if (!live) {
        reclaim(path, f, identity);
        return false;
    }
    if (f.protocol == (int32_t)CALIPER_LIVE_PROTOCOL_VERSION) {
        const CtlPeek c = peek_ctl(f.session);
        const bool owned = c.ok && c.client_pid == f.pid &&
                           (!f.start_unix_ms || c.start_ms == f.start_unix_ms);
        e.alive = owned && c.state == CALIPER_LIVE_SESSION_OPEN;
        e.starting = !c.ok;   // absent or not initialised yet
        if (owned) e.view_count = c.views;
        if (owned && c.viewer_pid > 0 && c.heartbeat_age_ns < CALIPER_LIVE_ATTACH_WINDOW_NS &&
            pid_alive(c.viewer_pid))
            e.viewer_pid = c.viewer_pid;
    } else {
        e.alive = true;   // its process runs; this viewer cannot attach (compatible = 0)
    }
    return true;
}

StreamHost::StreamHost(std::string hostname) : name(std::move(hostname)) {}

bool StreamHost::accepts(uint64_t version, const std::string&, uint64_t) const {
    return version == 1;  // The Mac writer uses the process identity format.
}

bool StreamHost::candidate(int directory, const std::string& n, bool&) const {
    const size_t tmp = n.find(".json.tmp.");
    if (tmp != std::string::npos) {
        const int32_t writer = (int32_t)std::atoi(n.c_str() + tmp + 10);
        struct stat st{};
        if (!pid_alive(writer) && fstatat(directory, n.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 && st.st_uid == getuid())
            unlinkat(directory, n.c_str(), 0);
        return false;
    }
    return true;
}

struct StreamRecord::Handle {
    int fd = -1;
    ~Handle() { if (fd >= 0) close(fd); }
};

StreamRecord::StreamRecord(int directory, const std::string& name, int flags)
    : handle_(std::make_unique<Handle>()) {
    handle_->fd = openat(directory, name.c_str(), O_RDONLY | flags);
}

StreamRecord::~StreamRecord() = default;
int StreamRecord::get() const { return handle_->fd; }

bool StreamRecord::live(int directory, const std::string& name, const struct stat& st, bool,
                        int32_t pid, uint64_t start_ms) const {
    struct stat current{};
    // A process on this host must have started before it wrote the record.
    const uint64_t proc_us = proc_start_us((int32_t)pid);
    if (!pid_alive((int32_t)pid) || (proc_us && start_ms && proc_us > start_ms * 1000ull + 1000000ull)) {
        if (fstatat(directory, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) == 0 && same_file(st, current))
            unlinkat(directory, name.c_str(), 0);
        return false;
    }
    return true;
}

}  // namespace caliper_live
