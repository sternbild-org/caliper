// The whole-file helper on macOS and Linux. The steps follow the procedure of
// LevelDB for its CURRENT file (db/filename.cc SetCurrentFile and
// util/env_posix.cc): write a new file, sync it, rename it over the target, and
// sync the folder so that the rename itself is on the disk.
#include "protocol/platform/whole_file_posix.h"

#include <cerrno>
#include <cinttypes>
#include <cstdint>
#include <random>
#include <string>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace caliper {
namespace fs = std::filesystem;

namespace {

std::error_code last_error() { return {errno, std::generic_category()}; }

class Descriptor {
public:
    explicit Descriptor(int fd) : fd_(fd) {}
    ~Descriptor() {
        if (fd_ >= 0) ::close(fd_);
    }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    int get() const { return fd_; }
    int release() {
        const int fd = fd_;
        fd_ = -1;
        return fd;
    }

private:
    int fd_;
};

// 64 random bits keep two writers of the same target apart: two writers pick the
// same name with a chance of about one in 2^64. A name that exists makes the
// exclusive creation fail, and the write reports that error.
std::string new_file_name(const std::string& target_name) {
    std::random_device source;
    const std::uint64_t value = (std::uint64_t{source()} << 32) | source();
    char digits[17];
    std::snprintf(digits, sizeof digits, "%016" PRIx64, value);
    return "." + target_name + "." + digits + ".tmp";
}

// As LevelDB SyncFd: on macOS, fsync gives the data to the drive but does not
// make the drive write its cache, and F_FULLFSYNC does (fsync(2) of macOS). A file
// system with no F_FULLFSYNC, such as a network volume, gets fsync.
bool sync_to_disk(int fd) {
#ifdef F_FULLFSYNC
    if (::fcntl(fd, F_FULLFSYNC) == 0) return true;
#endif
    int result;
    do result = ::fsync(fd);
    while (result != 0 && errno == EINTR);
    return result == 0;
}

}  // namespace

std::error_code write_whole_file_at(int folder, const fs::path& name, const FileFill& fill,
                                    FileDurability durability, FileAccess access) {
    if (name.empty() || name.has_parent_path()) return std::make_error_code(std::errc::invalid_argument);
    const std::string temp = new_file_name(name.native());
    const mode_t mode = access == FileAccess::owner ? (S_IRUSR | S_IWUSR) : 0666;
    // O_EXCL and O_NOFOLLOW: the new name must not exist, and a link that another
    // process puts there cannot redirect the write.
    Descriptor file(::openat(folder, temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode));
    if (file.get() < 0) return last_error();

    std::error_code error;
    std::FILE* out = ::fdopen(file.get(), "wb");
    if (!out) {
        error = last_error();
    } else {
        file.release();
        errno = 0;
        bool ok = fill(out) && std::fflush(out) == 0;
        if (!ok) error = errno ? last_error() : std::make_error_code(std::errc::io_error);
        if (ok && durability == FileDurability::disk && !sync_to_disk(::fileno(out))) {
            ok = false;
            error = last_error();
        }
        if (std::fclose(out) != 0 && ok) error = last_error();
    }
    if (!error && ::renameat(folder, temp.c_str(), folder, name.c_str()) != 0) error = last_error();
    if (error) {
        ::unlinkat(folder, temp.c_str(), 0);
        return error;
    }
    // The new file is in place for each reader now. The sync of the folder makes
    // the new entry survive a crash, and without it the old entry can return.
    if (durability == FileDurability::disk && !sync_to_disk(folder)) return last_error();
    return {};
}

std::error_code write_whole_file(const fs::path& target, const FileFill& fill, FileDurability durability,
                                 FileAccess access) {
    if (!target.has_filename()) return std::make_error_code(std::errc::invalid_argument);
    const fs::path parent = target.has_parent_path() ? target.parent_path() : fs::path(".");
    Descriptor folder(::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (folder.get() < 0) return last_error();
    return write_whole_file_at(folder.get(), target.filename(), fill, durability, access);
}

std::error_code write_whole_file(const fs::path& target, std::string_view bytes, FileDurability durability,
                                 FileAccess access) {
    return write_whole_file(
        target, [&](std::FILE* out) { return std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size(); },
        durability, access);
}

}  // namespace caliper
