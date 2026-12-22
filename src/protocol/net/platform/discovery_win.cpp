#include "protocol/net/platform/discovery.h"

namespace caliper_net {

bool check_token_access(const std::string&, std::string*) {
    // Windows checks the access control list when the caller opens the file.
    return true;
}

}  // namespace caliper_net
