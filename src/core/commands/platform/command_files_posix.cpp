#include "core/commands/platform/command_files.h"
#include "core/platform/file_time.h"
#include "protocol/caliper_codes.gen.h"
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

void capture_stamp(std::FILE* file, AgentPermissionsStamp& stamp) {
    if (struct stat st {}; ::fstat(::fileno(file), &st) == 0) stamp_of(st, stamp);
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
    if (::flock(fd_, LOCK_EX) != 0) {
        ::close(fd_);
        fd_ = -1;
        error_ = Error(caliper_codes::kPermissionsLockFailed, "The agent permissions could not be saved: their lock cannot be taken.",
                       lock);
    }
}

AgentPermissionsLock::~AgentPermissionsLock() {
    if (fd_ >= 0) {
        ::flock(fd_, LOCK_UN);
        ::close(fd_);
    }
}

}  // namespace caliper_builder
