#include "compute/live/platform/discovery.h"
#include "compute/live/platform/process_identity_linux.h"

namespace caliper_live {

// The producer holds a lock on its record.
bool version_2_runs(const std::string& path, const SessionFile&) { return lock_state(path) == LockState::Held; }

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

struct StreamRecord::Handle { ProcessFd fd; };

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
