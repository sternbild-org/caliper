#include "protocol/net/platform/discovery.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace caliper_net {

bool check_token_access(const std::string& path, std::string* err) {
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) {
        *err = "cannot read the token file " + path;
        return false;
    }
    // Group or other access exposes the session token.
    if (st.st_mode & 077) {
        *err = "the token file " + path + " can be read or written by other users; make it private (chmod 600)";
        return false;
    }
    return true;
}

bool write_private_file(const std::string& path, const std::string& text, std::string* err) {
    ::unlink(path.c_str());
    // Create the file exclusively with owner access before the first token byte.
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_TRUNC, 0600);
    if (fd < 0) {
        *err = "cannot write " + path;
        return false;
    }
    size_t offset = 0;
    while (offset < text.size()) {
        const ssize_t written = ::write(fd, text.data() + offset, text.size() - offset);
        if (written <= 0) break;
        offset += static_cast<size_t>(written);
    }
    ::close(fd);
    if (offset == text.size()) return true;
    ::unlink(path.c_str());
    *err = "cannot write " + path;
    return false;
}

}
