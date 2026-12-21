#include "core/workspace/platform/files.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace caliper_workspace::files {
std::error_code last_error() { return {errno, std::generic_category()}; }

std::error_code pin(DirectoryHandle& directory, const fs::path& root, const fs::path& parent, bool create) {
    auto& dir = directory.dir;
    // Keep one directory descriptor at each step. A link must not redirect a write.
    constexpr int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    dir.value = ::open(root.c_str(), flags);
    if (dir.value < 0) return last_error();
    for (const auto& part : parent) {
        if (create && ::mkdirat(dir.value, part.c_str(), 0777) && errno != EEXIST) return last_error();
        int child = ::openat(dir.value, part.c_str(), flags);
        if (child < 0) return last_error();
        ::close(dir.value);
        dir.value = child;
    }
    return {};
}

void lock_file(const ParentDirectory& parent, bool wait, FileHandle& file, std::error_code& ec) {
    // A lock must belong to a regular file. Nonblocking open rejects a stalled FIFO.
    file.value = ::openat(parent.dir.value, ".caliper-files.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (file.value < 0) { ec.assign(errno, std::generic_category()); return; }
    struct stat info{};
    if (::fstat(file.value, &info) || !S_ISREG(info.st_mode)) { ec = std::make_error_code(std::errc::invalid_argument); return; }
    int result;
    do { result = ::flock(file.value, LOCK_EX | (wait ? 0 : LOCK_NB)); } while (result < 0 && errno == EINTR);
    if (result < 0) ec.assign(errno, std::generic_category());
}

std::error_code open_file(const ParentDirectory& parent, const fs::path& name, bool append,
                          FileHandle& file, std::uintmax_t& size) {
    const int access = append ? O_WRONLY | O_APPEND : O_RDONLY;
    file.value = ::openat(parent.dir.value, name.c_str(), access | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (file.value < 0) return last_error();
    struct stat info{};
    if (::fstat(file.value, &info) || !S_ISREG(info.st_mode)) return std::make_error_code(std::errc::invalid_argument);
    // Check the descriptor because a child can replace a path or add a hard link.
    if (append && (info.st_nlink != 1 || info.st_uid != ::geteuid() || (info.st_mode & (S_IRWXG | S_IRWXO))))
        return std::make_error_code(std::errc::permission_denied);
    size = info.st_size;
    return {};
}
// On success the stream owns the descriptor.
FILE* file_stream(FileHandle& file, const char* mode) {
    FILE* stream = fdopen(file.value, mode);
    if (stream) file.value = -1;
    return stream;
}

std::error_code read_bytes(FileHandle& file, char* buffer, size_t capacity, size_t& count) {
    ssize_t n;
    do { n = ::read(file.value, buffer, capacity); } while (n < 0 && errno == EINTR);
    if (n < 0) return last_error();
    count = static_cast<size_t>(n);
    return {};
}

std::error_code begin_write(const ParentDirectory& parent, const fs::path& name, const fs::path& temp,
                            FileAccess access, TempFile& file) {
    const int dir = parent.dir.value;
    struct stat status{};
    if (::fstatat(dir, name.c_str(), &status, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(status.st_mode)) return std::make_error_code(std::errc::invalid_argument);
    } else if (errno != ENOENT) return last_error();
    // POSIX applies the mask at creation. A later chmod would expose private data.
    const auto mode = access == FileAccess::owner ? S_IRUSR | S_IWUSR : 0666;
    file.value = ::openat(dir, temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode);
    if (file.value < 0) return last_error();
    return {};
}

std::error_code finish_write(const ParentDirectory& parent, const fs::path& name, const fs::path& temp,
                             FileAccess, const TempFile&, std::error_code ec) {
    const int dir = parent.dir.value;
    if (!ec && ::renameat(dir, temp.c_str(), dir, name.c_str())) ec = last_error();
    if (ec) ::unlinkat(dir, temp.c_str(), 0);
    return ec;
}

std::error_code directory_names(const ParentDirectory& parent, std::vector<fs::path>& names) {
    FileHandle fd;
    fd.value = ::openat(parent.dir.value, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd.value < 0) return last_error();
    DIR* stream = ::fdopendir(fd.value);
    if (!stream) return last_error();
    fd.value = -1; // closed by closedir
    errno = 0;
    while (auto* entry = ::readdir(stream)) {
        const fs::path name(entry->d_name);
        if (name != "." && name != "..") names.push_back(name);
        errno = 0;
    }
    auto ec = errno ? last_error() : std::error_code{};
    ::closedir(stream);
    return ec;
}

std::error_code create_stage(const ParentDirectory& parent, const fs::path& name) {
    // Only the owner can inspect or change an incomplete stage.
    if (::mkdirat(parent.dir.value, name.c_str(), 0700)) return last_error();
    return {};
}

std::error_code move_exclusive(const ParentDirectory& source, const fs::path& a,
                               const ParentDirectory& dest, const fs::path& b) {
    struct stat info{};
    if (::fstatat(source.dir.value, a.c_str(), &info, AT_SYMLINK_NOFOLLOW)) return last_error();
    if (!S_ISDIR(info.st_mode)) return std::make_error_code(std::errc::not_a_directory);
    if (rename_exclusive(source.dir.value, a.c_str(), dest.dir.value, b.c_str())) return last_error();
    return {};
}

std::error_code check_entry(const ParentDirectory& parent, const fs::path& name, bool directory) {
    struct stat info{};
    if (::fstatat(parent.dir.value, name.c_str(), &info, AT_SYMLINK_NOFOLLOW)) return last_error();
    if (directory ? !S_ISDIR(info.st_mode) : !S_ISREG(info.st_mode)) return std::make_error_code(std::errc::invalid_argument);
    return {};
}

std::error_code unlink_entry(const ParentDirectory& parent, const fs::path& name, bool directory) {
    if (::unlinkat(parent.dir.value, name.c_str(), directory ? AT_REMOVEDIR : 0)) return last_error();
    return {};
}
}  // namespace caliper_workspace::files
