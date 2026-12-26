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
    explicit State(const fs::path& lock_path) {
        const std::string path = lock_path.string();
        fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd_ >= 0) {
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
    int fd_ = -1;
    bool locked_ = false;
};

// A rename publishes the whole stamp, thus a reader needs no lock and never waits for a writer.
StampLock::StampLock(const fs::path& dir, Mode mode)
    : state_(mode == Mode::Exclusive ? std::make_unique<State>(dir / ".caliper-data.lock") : nullptr) {}
StampLock::~StampLock() = default;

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
