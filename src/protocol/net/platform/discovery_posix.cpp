#include "protocol/net/platform/discovery.h"

#include <sys/stat.h>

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

}  // namespace caliper_net
