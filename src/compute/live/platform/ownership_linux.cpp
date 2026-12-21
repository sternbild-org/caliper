#include "compute/live/platform/ownership_linux.h"

namespace caliper_live {
uint64_t proc_start_us(int32_t pid) {
    if (pid <= 0) return 0;
    static const long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) return 0;
    // A proc mount can use a parent PID namespace. The self link still
    // identifies the caller when its local PID differs from the procfs PID.
    const std::string path = pid == getpid() ? "/proc/self/stat" : "/proc/" + std::to_string(pid) + "/stat";
    const uint64_t ticks = proc_stat_start_ticks(read_proc_file(path));
    return ticks / hz * 1000000ull + ticks % hz * 1000000ull / hz;
}


uint64_t now_ns() {
    timespec ts{};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

bool supports_record_lock() { return true; }

struct SessionDirectoryLock::Guard {
    LockFd lock;
};

SessionDirectoryLock::SessionDirectoryLock(const std::string& path, bool wait)
    : guard_(std::make_unique<Guard>()) {
    LockFd& lock = guard_->lock;
    const size_t slash = path.rfind('/');
    const std::string dir = slash == std::string::npos ? "." : path.substr(0, slash ? slash : 1);
    // A lock needs no access mode. Write access lets NFS emulate the lock,
    // and read access is the alternative when a umask removed write access.
    const std::string file = dir + "/.lock";
    // O_NONBLOCK: a FIFO under this name must not stop the open.
    lock.open([&] {
        const int flags = O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
        const int fd = open(file.c_str(), O_WRONLY | O_CREAT | flags, 0600);
        return fd < 0 && errno == EACCES ? open(file.c_str(), O_RDONLY | flags) : fd;
    });
    if (lock.get() < 0) return;
    struct stat st{};
    if (fstat(lock.get(), &st) != 0 || !S_ISREG(st.st_mode)) {
        lock.close();
        errno = EINVAL;
        return;
    }
    int rc;
    do { rc = flock(lock.get(), wait ? LOCK_EX : LOCK_EX | LOCK_NB); } while (rc < 0 && errno == EINTR);
    if (rc < 0) { const int error = errno; lock.close(); errno = error; }
}

SessionDirectoryLock::~SessionDirectoryLock() = default;

SessionDirectoryLock::operator bool() const { return guard_->lock.get() >= 0; }

}  // namespace caliper_live
