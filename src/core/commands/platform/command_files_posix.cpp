#include "core/commands/platform/command_files.h"
#include "core/platform/file_time.h"
#include "protocol/caliper_codes.gen.h"
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
namespace caliper_builder {
namespace fs = std::filesystem;
namespace {
void stamp_of(const struct stat& st, AgentPermissionsStamp& out) {
    out.exists = true;
    out.size = static_cast<long long>(st.st_size);
    out.dev = static_cast<unsigned long long>(st.st_dev);
    out.ino = static_cast<unsigned long long>(st.st_ino);
    out.mode = static_cast<unsigned long>(st.st_mode & 07777);
    out.uid = static_cast<long long>(st.st_uid);
    const auto time = caliper::platform::modified_time(st);
    out.mtime_ns = static_cast<long long>(time.tv_sec) * 1000000000LL + time.tv_nsec;
}

}  // namespace

namespace command_files {

std::FILE* open_file(const fs::path& path, const char* mode) { return std::fopen(path.c_str(), mode); }

long current_owner() { return static_cast<long>(::geteuid()); }

Access check_access(const fs::path& path, long owner) {
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) return Access::unreadable;
    // Only the owner can choose what a command may do on their behalf.
    if (st.st_mode & (S_IWGRP | S_IWOTH)) return Access::writable_by_others;
    if (static_cast<long>(st.st_uid) != owner) return Access::wrong_owner;
    return Access::allowed;
}

std::string write_temp(const fs::path& tmp, const std::string& text, AgentPermissionsStamp& stamp) {
    // Start with owner access only, even while another process can see the temporary name.
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_TRUNC, 0600);
    if (fd < 0) return "the temporary file cannot be made";
    std::size_t done = 0;
    while (done < text.size()) {
        const ssize_t n = ::write(fd, text.data() + done, text.size() - done);
        if (n <= 0) {
            ::close(fd);
            return "the temporary file cannot be written";
        }
        done += static_cast<std::size_t>(n);
    }
    ::fchmod(fd, 0600);
    // The rename keeps the file's identity, size and modification time.
    if (struct stat st {}; ::fstat(fd, &st) == 0) stamp_of(st, stamp);
    if (::close(fd) != 0) return "the temporary file cannot be closed";
    return {};
}

AgentPermissionsStamp published_stamp(const std::string&, const AgentPermissionsStamp& stamp) {
    return stamp;  // Rename preserves the identity of the open file.
}

}  // namespace command_files

AgentPermissionsStamp agent_permissions_stamp(const std::string& path) {
    AgentPermissionsStamp out;
    struct stat st {};
    if (::stat(fs::u8path(path).c_str(), &st) != 0) return out;
    stamp_of(st, out);
    return out;
}
AgentPermissionsLock::AgentPermissionsLock(const std::string& path) {
    const std::string lock = path + ".lock";
    std::error_code ec;
    const fs::path parent = fs::u8path(path).parent_path();
    if (!parent.empty()) fs::create_directories(parent, ec);
    fd_ = ::open(lock.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd_ < 0) {
        error_ = Error(caliper_codes::kPermissionsLockFailed, "The agent permissions could not be saved: their lock file cannot be opened.",
                       lock);
        return;
    }
    // Settings save on the frame thread. Another process can hold the lock indefinitely.
    if (::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
        const bool busy = errno == EWOULDBLOCK;
        ::close(fd_);
        fd_ = -1;
        error_ = busy ? Error(caliper_codes::kCommandBusy, "Another process holds the permissions file.", lock)
                      : Error(caliper_codes::kPermissionsLockFailed, "The permissions lock cannot be taken.", lock);
    }
}

AgentPermissionsLock::~AgentPermissionsLock() {
    if (fd_ >= 0) {
        ::flock(fd_, LOCK_UN);
        ::close(fd_);
    }
}

}  // namespace caliper_builder
