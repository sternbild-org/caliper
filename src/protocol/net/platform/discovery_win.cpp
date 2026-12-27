#include "protocol/net/platform/discovery.h"

#include <fstream>

namespace caliper_net {

bool check_token_access(const std::string&, std::string*) {
    // Windows checks the access control list when the caller opens the file.
    return true;
}

bool write_private_file(const std::string& path, const std::string& text) {
    // The parent directory supplies the access control list.
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
    return static_cast<bool>(file);
}

}
