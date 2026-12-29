#include "core/workspace/platform/files.h"
#include "core/jobs/job_control.h"
#include <atomic>
#include <dirent.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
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

namespace {
// SIGURG has no default action. Keep a host's own signal handler intact.
// A signal between the last cancel check and flock must also end the wait.
// The jump covers only this system call, with no C++ objects to unwind.
thread_local sigjmp_buf lock_wait;
thread_local volatile sig_atomic_t in_lock_wait = 0;

void interrupt_lock(int) {
    if (in_lock_wait) siglongjmp(lock_wait, 1);
}

bool can_interrupt_lock() {
    static const bool installed = [] {
        struct sigaction action{};
        if (sigaction(SIGURG, nullptr, &action) != 0 || action.sa_handler != SIG_DFL) return false;
        sigemptyset(&action.sa_mask);
        action.sa_handler = interrupt_lock;
        action.sa_flags = 0;
        return sigaction(SIGURG, &action, nullptr) == 0;
    }();
    struct sigaction current{};
    return installed && sigaction(SIGURG, nullptr, &current) == 0 && current.sa_handler == interrupt_lock;
}

int lock_for_job(int fd, caliper_builder::JobControl& control) {
    if (::flock(fd, LOCK_EX | LOCK_NB) == 0) return 0;
    if (errno != EWOULDBLOCK || !can_interrupt_lock()) return errno;
    sigset_t signal, previous;
    sigemptyset(&signal);
    sigaddset(&signal, SIGURG);
    if (const int error = pthread_sigmask(SIG_UNBLOCK, &signal, &previous)) return error;
    std::atomic<bool> cancelled{false};
    control.interrupt_with([worker = pthread_self(), &cancelled] {
        cancelled = true;
        pthread_kill(worker, SIGURG);
    });
    int error;
    do {
        if (sigsetjmp(lock_wait, 1)) {
            error = EINTR;
        } else {
            in_lock_wait = 1;
            error = cancelled ? ECANCELED : ::flock(fd, LOCK_EX) == 0 ? 0 : errno;
        }
        in_lock_wait = 0;
    } while (error == EINTR && !cancelled);
    control.interrupt_with({});
    pthread_sigmask(SIG_SETMASK, &previous, nullptr);
    return cancelled ? ECANCELED : error;
}
}  // namespace

void lock_file(const ParentDirectory& parent, bool wait, FileHandle& file, std::error_code& ec,
               caliper_builder::JobControl* control) {
    // A lock must belong to a regular file. Nonblocking open rejects a stalled FIFO.
    file.value = ::openat(parent.dir.value, ".caliper-files.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
    if (file.value < 0) { ec.assign(errno, std::generic_category()); return; }
    struct stat info{};
    if (::fstat(file.value, &info) || !S_ISREG(info.st_mode)) { ec = std::make_error_code(std::errc::invalid_argument); return; }
    if (control && wait) {
        if (int error = lock_for_job(file.value, *control)) ec.assign(error, std::generic_category());
        return;
    }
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
    if (rename_exclusive(source.dir.value, a.c_str(), dest.dir.value, b.c_str()) == 0) return {};
    if (!exclusive_rename_unsupported(errno)) return last_error();

    // As in gnulib renameatu, check the name without following a link.
    // A directory that arrives after this check can only be replaced if empty.
    if (::fstatat(dest.dir.value, b.c_str(), &info, AT_SYMLINK_NOFOLLOW) == 0)
        return std::make_error_code(std::errc::file_exists);
    if (errno != ENOENT) return last_error();
    if (::renameat(source.dir.value, a.c_str(), dest.dir.value, b.c_str()) == 0) return {};
    if (errno == ENOTEMPTY) return std::make_error_code(std::errc::file_exists);
    return last_error();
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
