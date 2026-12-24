#pragma once

#include "compute/live/live_shm.h"
#include <pthread.h>
#include <sys/file.h>

namespace caliper_live {
// Field 2 can contain spaces, closing parentheses and newlines. Fields 3
// through 22 begin after the last closing parenthesis.
inline uint64_t proc_stat_start_ticks(std::string_view stat) {
    const size_t end = stat.rfind(')');
    if (end == std::string_view::npos || stat.substr(end + 1, 1) != " ") return 0;
    stat.remove_prefix(end + 2);
    for (int field = 3; field < 22; ++field) {
        const size_t sep = stat.find(' ');
        if (sep == std::string_view::npos) return 0;
        stat.remove_prefix(sep + 1);
    }
    const auto start = stat.substr(0, stat.find(' '));
    uint64_t ticks = 0;
    const auto parsed = std::from_chars(start.data(), start.data() + start.size(), ticks);
    return parsed.ec == std::errc{} && parsed.ptr == start.data() + start.size() ? ticks : 0;
}

inline std::string read_proc_file(const std::string& path) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) return {};
    std::string value;
    char buffer[4096];
    while (const size_t n = std::fread(buffer, 1, sizeof buffer, fp)) value.append(buffer, n);
    const bool ok = !std::ferror(fp);
    std::fclose(fp);
    return ok ? value : std::string{};
}

// Linux stores a boot-relative start time in the local session identity.

inline const std::string& boot_id() {
    static const std::string id = [] {
        std::string value = read_proc_file("/proc/sys/kernel/random/boot_id");
        if (!value.empty() && value.back() == '\n') value.pop_back();
        return value;
    }();
    return id;
}

// --- Linux ownership locks ------------------------------------------------------
// A Linux producer proves that it is alive with a lock, never with its PID. A
// PID has no meaning in another PID namespace, but a lock belongs to the inode
// and every process that can open the name sees it. See
// docs/development/platform-and-memory.md, "Session Ownership on Linux".
//
//   flock(LOCK_EX) on the control    the producer, from before the name exists
//                                    until after it unlinks the name
//   F_OFD_SETLK on control byte 0    one process that reclaims a dead session
//   F_OFD_SETLK on control byte 1    the one reader of the session
//
// All three belong to an open file description. The kernel releases them when
// the last reference to that description goes, which includes process death.
// A shared mapping is also a reference, and a fork child inherits mappings.
// Each lock thus uses a description of its own that no mapping comes from.
constexpr off_t kReclaimLockByte = 0;
constexpr off_t kReaderLockByte = 1;

inline bool ofd_try_lock(int fd, off_t byte) {
    struct flock lock{};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    lock.l_start = byte;
    lock.l_len = 1;
    return fcntl(fd, F_OFD_SETLK, &lock) == 0;
}

// True when another open file description holds the reader lock. F_OFD_GETLK
// takes no lock, so the session list never refuses a reader that it probes.
inline bool reader_lock_held(int fd) {
    struct flock lock{};
    lock.l_type = F_WRLCK;
    lock.l_whence = SEEK_SET;
    lock.l_start = kReaderLockByte;
    lock.l_len = 1;
    return fcntl(fd, F_OFD_GETLK, &lock) == 0 && lock.l_type != F_UNLCK;
}


// The probe takes a shared lock for an instant when the producer has gone.
inline LockState probe_owner_lock(int fd) {
    int rc;
    do { rc = flock(fd, LOCK_SH | LOCK_NB); } while (rc != 0 && errno == EINTR);
    if (rc == 0) {
        flock(fd, LOCK_UN);
        return LockState::Free;
    }
    return errno == EWOULDBLOCK ? LockState::Held : LockState::Unknown;
}

inline bool producer_lock_held(int fd) { return probe_owner_lock(fd) == LockState::Held; }

// A fork child shares the parent's open file descriptions, and thus its locks.
// O_CLOEXEC releases them on exec. For a child that does not exec, a fork
// handler closes each lock descriptor in the child. The parent's description,
// and thus its lock, stays in place.
//
// LockFd is the only holder of a lock descriptor. Its registry has one mutex,
// and the fork prepare handler holds that mutex across the fork. Each open,
// transfer and close changes the descriptor and the registry inside one hold
// of the mutex. A fork in another thread thus sees each lock descriptor either
// registered or closed, and the child handler closes all that it sees.
class LockFd {
public:
    LockFd() {
        static std::once_flag once;
        std::call_once(once, [] { pthread_atfork(prepare, parent, child); });
        std::lock_guard<std::mutex> lk(mu());
        all().push_back(this);
    }
    template <typename Opener> explicit LockFd(Opener&& opener) : LockFd() { open(opener); }
    LockFd(const LockFd&) = delete;
    LockFd& operator=(const LockFd&) = delete;
    ~LockFd() {
        std::lock_guard<std::mutex> lk(mu());
        shut();
        auto& v = all();
        for (size_t i = 0; i < v.size(); ++i)
            if (v[i] == this) { v[i] = v.back(); v.pop_back(); break; }
    }

    int get() const { return fd_; }
    // Hold the result of opener(). errno is that of opener().
    template <typename Opener> void open(Opener&& opener) {
        int error;
        {
            std::lock_guard<std::mutex> lk(mu());
            shut();
            enroll();
            const int fd = opener();
            error = errno;
            if (window()) window()();
            fd_ = fd;
        }
        errno = error;
    }
    void take(LockFd& from) {
        std::lock_guard<std::mutex> lk(mu());
        shut();
        enroll();
        fd_ = std::exchange(from.fd_, -1);
    }
    void close() {
        std::lock_guard<std::mutex> lk(mu());
        shut();
    }

    // For the test only: a function that runs inside the open interval and
    // inside the close interval, while the registry mutex is held.
    static void (*&window())() { static void (*hook)() = nullptr; return hook; }

private:
    void shut() {
        if (fd_ < 0) return;
        if (window()) window()();
        ::close(fd_);
        fd_ = -1;
    }
    void enroll() {
        auto& v = all();
        if (std::find(v.begin(), v.end(), this) == v.end()) v.push_back(this);
    }
    static std::mutex& mu() { static std::mutex m; return m; }
    static std::vector<LockFd*>& all() { static std::vector<LockFd*> v; return v; }
    static void prepare() { mu().lock(); }
    static void parent() { mu().unlock(); }
    static void child() {
        for (LockFd* lock : all())
            if (lock->fd_ >= 0) { ::close(lock->fd_); lock->fd_ = -1; }
        // An object on the stack of another thread has no owner in the child,
        // so no entry stays. An object that opens again enrolls again.
        all().clear();
        mu().unlock();
    }
    int fd_ = -1;
};
// A replacement means the original name has already gone. The caller
// keeps the original inode pinned through the comparison.
inline bool unlink_owned_shm(const std::string& name, const struct stat& identity) {
    struct stat current{};
    if (lstat(("/dev/shm" + name).c_str(), &current) != 0) return errno == ENOENT;
    if (!same_file(identity, current)) return true;
    return shm_unlink(name.c_str()) == 0 || errno == ENOENT;
}
// The directory lock covers the choice of name and the transfer between
// inodes. Keep the old record locked until the new record has its name.
inline bool write_owned_session_file(std::string& path, const std::string& stem, const SessionFile& f,
                                     std::string* why, LockFd& published) {
    const SessionDirectoryLock lock(path.empty() ? stem : path);
    if (!lock) { if (why) *why = std::string("lock(session directory): ") + std::strerror(errno); return false; }
    const bool first = path.empty();
    std::string next = path;
    struct stat st{};
    if (first) {
        next = stem + ".json";
        for (uint64_t n = 1; lstat(next.c_str(), &st) == 0; ++n)
            next = stem + "-" + std::to_string(n) + ".json";
        if (errno != ENOENT) {
            if (why) *why = "lstat('" + next + "'): " + std::strerror(errno);
            return false;
        }
    } else if (fstat(published.get(), &st) != 0 || !session_file_matches(path, st)) {
        if (why) *why = "session record changed";
        return false;
    }

    const std::string base = session_temp_path(next);
    std::string tmp = base;
    LockFd replacement;
    for (uint64_t n = 1;; ++n) {
        replacement.open([&] {
            return open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        });
        if (replacement.get() >= 0 || errno != EEXIST) break;
        tmp = base + "-" + std::to_string(n);
    }
    const int fd = replacement.get();
    if (fd < 0) { if (why) *why = "open('" + tmp + "'): " + std::strerror(errno); return false; }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        if (why) *why = std::string("lock(session record): ") + std::strerror(errno);
        unlink(tmp.c_str());
        return false;
    }
    if (!publish_session_file(next, tmp, f, fd, first, why)) return false;
    published.take(replacement);
    if (first) path = std::move(next);   // callers can keep a pointer to the published path
    return true;
}

inline LockState session_record_lock(const std::string& path, const struct stat& identity) {
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return LockState::Unknown;
    struct stat st{};
    // The read descriptor never keeps an exclusive lock or backs a mapping.
    const LockState result = fstat(fd, &st) == 0 && same_file(identity, st) ? probe_owner_lock(fd)
                                                                          : LockState::Unknown;
    close(fd);
    return result;
}

}  // namespace caliper_live
