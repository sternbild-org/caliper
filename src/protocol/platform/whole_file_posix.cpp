// The whole-file helper on macOS and Linux. The steps follow the procedure of
// LevelDB for its CURRENT file (db/filename.cc SetCurrentFile and
// util/env_posix.cc): write a new file, sync it, rename it over the target, and
// sync the folder so that the rename itself is on the disk.
#include "protocol/platform/whole_file_posix.h"

#include "protocol/platform/whole_file_state.h"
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


std::FILE* open_shared_reader(const fs::path& path) { return std::fopen(path.c_str(), "rb"); }

WholeFile::State::~State() {
    if (out) std::fclose(out);
    if (!temp.empty()) ::unlinkat(folder, temp.c_str(), 0);
    if (folder >= 0) ::close(folder);
}

std::error_code WholeFile::State::sync() {
    return sync_to_disk(::fileno(out)) ? std::error_code{} : last_error();
}

std::error_code WholeFile::create(const fs::path& target, FileDurability durability, FileAccess access) {
    return create_at(AT_FDCWD, target, durability, access);
}

std::error_code WholeFile::create_at(int parent, const fs::path& target, FileDurability durability, FileAccess access) {
    if (!target.has_filename()) return std::make_error_code(std::errc::invalid_argument);
    auto s = std::make_unique<State>();
    s->target = target.filename();
    s->durability = durability;
    const fs::path dir = target.has_parent_path() ? target.parent_path() : fs::path(".");
    s->folder = ::openat(parent, dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (s->folder < 0) return last_error();
    auto temp = new_file_name(s->target.native());
    const mode_t mode = access == FileAccess::owner ? (S_IRUSR | S_IWUSR) : 0666;
    Descriptor file(::openat(s->folder, temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode));
    if (file.get() < 0) return last_error();
    // Only an exclusive create gives this stage ownership of the name.
    s->temp = std::move(temp);
    s->out = ::fdopen(file.get(), "wb");
    if (!s->out) return last_error();
    file.release();
    state_ = std::move(s);
    return {};
}

std::error_code WholeFile::commit(bool exclusive) {
    if (auto ec = finish()) return ec;
    auto& s = *state_;
    const int dir = s.folder;
    const auto rename = exclusive ? rename_exclusive : ::renameat;
    if (rename(dir, s.temp.c_str(), dir, s.target.c_str())) return last_error();
    s.temp.clear();
    if (s.durability == FileDurability::disk && !sync_to_disk(dir)) return last_error();
    return {};
}

std::error_code publish_new_entry(const fs::path& stage, const fs::path& target) {
    if (rename_exclusive(AT_FDCWD, stage.c_str(), AT_FDCWD, target.c_str())) return last_error();
    return {};
}

std::error_code write_whole_file_at(int folder, const fs::path& name, const FileFill& fill,
                                    FileDurability durability, FileAccess access) {
    if (name.has_parent_path()) return std::make_error_code(std::errc::invalid_argument);
    WholeFile file;
    if (auto ec = file.create_at(folder, name, durability, access)) return ec;
    if (!fill(file.stream())) return std::make_error_code(std::errc::io_error);
    return file.publish();
}

}  // namespace caliper
