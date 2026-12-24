#include "app/pages/platform/recent_lock.h"
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace caliper_host {
namespace {
struct DirectoryLock final : ProjectLock {
    int fd = -1;
    ~DirectoryLock() override { if (fd >= 0) ::close(fd); }
};
}

std::unique_ptr<ProjectLock> lock_projects(const std::filesystem::path& dir, std::string* why, bool* busy) {
    auto lock = std::make_unique<DirectoryLock>();
    lock->fd = ::open(dir.c_str(), O_RDONLY | O_CLOEXEC);
    if (lock->fd >= 0) {
        // The UI requests a nonblocking lock and retries a busy folder later.
        int result;
        do { result = ::flock(lock->fd, LOCK_EX | (busy ? LOCK_NB : 0)); } while (result < 0 && errno == EINTR);
        if (result == 0) return lock;
        if (busy && (errno == EWOULDBLOCK || errno == EAGAIN)) *busy = true;
    }
    if (why) *why = std::generic_category().message(errno);
    return {};
}
}
