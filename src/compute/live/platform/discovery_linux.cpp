#include "compute/live/platform/discovery.h"
#include "compute/live/platform/ownership_linux.h"

namespace caliper_live {
// Discovery and cleanup open names that another program can replace. On Linux
// a FIFO under such a name must not stop the open.
const int kPeekFlags = O_RDONLY | O_NONBLOCK;

bool inspect_control(const struct stat&, bool full) { return full; }

void inspect_locks(int fd, const struct stat& st, CtlPeek& result) {
    result.inode = (uint64_t)st.st_ino;
    if (result.any_version_pid > 0) result.producer = probe_owner_lock(fd);
    result.reader = result.ok && reader_lock_held(fd);
}

bool same_control(int, const std::string&, const struct stat&, const struct stat&, const CtlPeek&) {
    return true;  // The caller compared both device and inode.
}

bool stale_temp(int32_t, const char* suffix, const char* last) {
    // A writer holds the directory lock. It can append a positive attempt number.
    if (suffix != last) {
        if (*suffix != '-') return false;
        uint64_t attempt = 0;
        const auto extra = std::from_chars(suffix + 1, last, attempt);
        if (extra.ec != std::errc{} || extra.ptr != last || attempt == 0) return false;
    }
    return true;
}

bool allow_foreign_view(const CtlPeek* ctl) { return ctl != nullptr; }

bool view_owner(const CaliperLiveSegmentHeader* h, const CtlPeek*, int32_t pid, const struct stat& st) {
    return h->version == CALIPER_LIVE_PROTOCOL_VERSION && h->writer_pid == pid &&
           header_ok(h, static_cast<uint64_t>(st.st_size), nullptr);
}

// The Linux rule has two parts. The object must be a complete control of this
// session, and its producer lock must be free. No PID takes part: a PID from
// another namespace can be absent here while its process runs.
bool reclaim_shm_session(const std::string& session, const SessionFile* stale, bool ended) {
    const std::string name = ctl_name(session);
    const LockFd control([&] { return shm_open(name.c_str(), O_RDWR, 0); });
    const int open_error = errno;
    const int fd = control.get();
    if (fd < 0) {
        if (open_error != ENOENT) return false;
        // The control went without its views only if another program removed
        // it. Finish the views that still identify the writer of this record.
        if (stale) {
            for (const auto& segment : stale->segments)
                if (!reclaim_view(session, segment, stale->pid, nullptr)) return false;
        }
        return true;
    }
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_uid != getuid()) return false;
    // One process reclaims at a time, including two threads of one process.
    if (!ofd_try_lock(fd, kReclaimLockByte)) return false;
    // The locks are on fd, so no mapping can come from it: a fork child keeps
    // mappings. Read the control through a second description of the inode.
    auto peek = [&] {
        CtlPeek result;
        const int view = shm_open(name.c_str(), kPeekFlags, 0);
        if (view < 0) return result;
        struct stat same{};
        if (fstat(view, &same) == 0 && same_file(st, same)) result = peek_ctl(view, same, session);
        close(view);
        return result;
    };
    // The producer writes these identity fields once, before the name exists.
    const CtlPeek identity = peek();
    if (stale && identity.ok &&
        (identity.client_pid != stale->pid || identity.start_ms != stale->start_unix_ms ||
         (stale->control_ino && stale->control_ino != (uint64_t)st.st_ino)))
        return true;   // Only the obsolete record belongs to this cleanup.
    // A name without a complete control has no proof of ownership.
    if (!identity.ok) return false;
    // The lock is the proof of life. It stays with this descriptor until the
    // name has gone, so the table below cannot change.
    while (flock(fd, ended ? LOCK_EX : LOCK_EX | LOCK_NB) != 0)
        if (errno != EINTR) return false;
    const CtlPeek ctl = peek();
    if (!ctl.ok || !control_is_current(session, st, ctl)) return false;

    bool complete = true;
    std::vector<std::string> names = ctl.segments;
    if (stale) names.insert(names.end(), stale->segments.begin(), stale->segments.end());
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    for (const auto& segment : names)
        if (!reclaim_view(session, segment, ctl.client_pid, &ctl)) complete = false;
    // Keep the control and record for a later attempt on any incomplete step.
    return complete && unlink_owned_shm(name, st);
}

SessionHost::SessionHost() { have_shm = stat("/dev/shm", &shm) == 0; }

bool SessionHost::describe(const std::string& path, const SessionFile& f, const struct stat& identity,
                           SessionEntry& e) const {
    // A lister with another /dev/shm cannot reclaim this record's views.
    // Legacy records can prove ownership only through a matching control.
    if (f.control_ino &&
        (!have_shm || f.shm_dev != (uint64_t)shm.st_dev || f.shm_dir_ino != (uint64_t)shm.st_ino ||
         (!f.boot.empty() && f.boot != boot_id()))) return false;
    const CtlPeek c = peek_ctl(f.session);
    const bool owned = c.any_version_pid == f.pid && c.start_ms == f.start_unix_ms &&
                       c.version == (uint32_t)f.protocol && (!f.control_ino || c.inode == f.control_ino);
    const LockState owner = owned ? c.producer :
                            f.control_ino ? session_record_lock(path, identity) : LockState::Unknown;
    if (owner == LockState::Free) reclaim(path, f, identity);
    if (owner != LockState::Held || (!owned && !c.missing) ||
        !session_file_matches(path, identity)) return false;
    e.alive = owned && c.state == CALIPER_LIVE_SESSION_OPEN;
    e.starting = c.missing;
    if (owned && c.ok) {
        e.view_count = c.views;
        e.viewed = c.reader;
        if (e.viewed && c.viewer_pid > 0) e.viewer_pid = c.viewer_pid;
    }
    return true;
}

StreamHost::StreamHost(std::string hostname) : name(std::move(hostname)) {
    struct stat net{};
    if (stat("/proc/thread-self/ns/net", &net) == 0) net_ns = net.st_ino;
}

bool StreamHost::accepts(uint64_t version, const std::string& boot, uint64_t network) const {
    // Version 2 adds an owner lock and identifies the network namespace.
    return version == 2 && !boot_id().empty() && boot == boot_id() && net_ns && network == net_ns;
}

bool StreamHost::candidate(int, const std::string& n, bool& temporary) const {
    // The writer appends a 16-digit hexadecimal nonce to temporary records.
    constexpr std::string_view kTempMarker = ".tmp.v2.";
    const size_t tmp = n.rfind(kTempMarker);
    temporary = tmp != std::string::npos && tmp + kTempMarker.size() + 16 == n.size() &&
        n.find_first_not_of("0123456789abcdef", tmp + kTempMarker.size()) == std::string::npos;
    return true;
}

struct StreamRecord::Handle { LockFd fd; };

StreamRecord::StreamRecord(int directory, const std::string& name, int flags)
    : handle_(std::make_unique<Handle>()) {
    handle_->fd.open([&] {
        // Exclusive flock needs write access on some file systems.
        const int fd = openat(directory, name.c_str(), O_RDWR | flags);
        if (fd < 0 && (errno == EACCES || errno == EROFS))
            return openat(directory, name.c_str(), O_RDONLY | flags);
        return fd;
    });
}

StreamRecord::~StreamRecord() = default;
int StreamRecord::get() const { return handle_->fd.get(); }

bool StreamRecord::live(int directory, const std::string& name, const struct stat& st, bool temporary,
                        int32_t, uint64_t) const {
    const int fd = get();
    struct stat current{};
    // The writer locks each inode before it writes the record. Hold a cleanup
    // lock until unlink and recheck the name against the opened inode. A
    // writer can replace only its own, still-locked publication.
    int rc;
    do { rc = flock(fd, LOCK_EX | LOCK_NB); } while (rc < 0 && errno == EINTR);
    const bool live = rc < 0 && errno == EWOULDBLOCK;
    if (rc < 0 && !live) return false;
    if (fstatat(directory, name.c_str(), &current, AT_SYMLINK_NOFOLLOW) != 0 || !same_file(st, current))
        return false;
    if (rc == 0) unlinkat(directory, name.c_str(), 0);
    return live && !temporary;
}

}  // namespace caliper_live
