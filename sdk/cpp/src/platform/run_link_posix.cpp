#include "platform/run_link.h"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

namespace caliper::detail {
namespace fs = std::filesystem;
std::string read_env_var(const char* name) {
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

LinkResult publish_link(const fs::path& tmp, const fs::path& target, const std::string& content,
                        std::string* err) {
    const std::string tmp_str = tmp.string();
    // The file contains the session token. Only its owner may read it.
    const int fd = ::open(tmp_str.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        if (errno == EEXIST) return LinkResult::collision;
        if (err) *err = "could not open temporary file " + tmp_str + ": " + std::strerror(errno);
        return LinkResult::failed;
    }

    size_t written = 0;
    bool ok = true;
    int write_err = 0;
    while (written < content.size()) {
        const ssize_t n = ::write(fd, content.data() + written, content.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            write_err = errno;
            ok = false;
            break;
        }
        written += static_cast<size_t>(n);
    }
    const int close_rc = ::close(fd);
    if (!ok || close_rc != 0) {
        const int e = write_err != 0 ? write_err : errno;
        ::unlink(tmp_str.c_str());
        if (err) *err = "failed writing temporary file " + tmp_str + ": " + std::strerror(e);
        return LinkResult::failed;
    }
    const std::string target_str = target.string();
    if (::rename(tmp_str.c_str(), target_str.c_str()) != 0) {
        const int e = errno;
        ::unlink(tmp_str.c_str());
        if (err) *err = "failed renaming temporary file to " + target_str + ": " + std::strerror(e);
        return LinkResult::failed;
    }
    return LinkResult::published;
}
}
