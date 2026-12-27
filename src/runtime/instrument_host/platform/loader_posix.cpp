#include "runtime/instrument_host/platform/loader.h"
#include <fstream>
#include <dlfcn.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace caliper_host {
void* lib_open(const char* path) {
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
}
void* lib_sym(void* h, const char* name) {
    return dlsym(h, name);
}
std::string lib_error() {
    const char* e = dlerror();
    return e ? e : "unknown dlopen error";
}

struct StampLock::State {
    State(const fs::path& lock_path, Mode mode) {
        if (mode == Mode::Exclusive) process_ = std::unique_lock<std::mutex>(stamp_mutex());
        const std::string path = lock_path.string();
        fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd_ < 0 && mode == Mode::Shared && (errno == EACCES || errno == EROFS)) {
            fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        }
        if (mode == Mode::Shared) {
            locked_ = fd_ >= 0;
        } else if (fd_ >= 0) {
            int rc;
            do rc = ::flock(fd_, LOCK_EX); while (rc != 0 && errno == EINTR);
            locked_ = rc == 0;
        }
    }
    ~State() {
        if (fd_ >= 0) {
            if (locked_) ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
    }
    std::unique_lock<std::mutex> process_;
    int fd_ = -1;
    bool locked_ = false;
};

StampLock::StampLock(const fs::path& dir, Mode mode)
    : state_(std::make_unique<State>(dir / ".caliper-data.lock", mode)) {}
StampLock::~StampLock() = default;
bool StampLock::locked() const { return state_->locked_; }

toml::table read_stamp(const fs::path& stamp) {
    return toml::parse_file(stamp.string());
}

// Writes `body` to `tmp`, flushes it, and atomically replaces `stamp` with it.
// Removes `tmp` on failure.
bool write_and_replace_stamp(const fs::path& tmp, const fs::path& stamp,
                             const std::string& body) {
    std::error_code ec;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(body.data(), (std::streamsize)body.size());
        out.flush();
        if (!out) {
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, stamp, ec);   // replaces the old stamp in one step
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}
}  // namespace caliper_host
