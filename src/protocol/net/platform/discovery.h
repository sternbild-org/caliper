#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace caliper_net {

// Check access before the hub reads a token. Create the temporary discovery
// file with the host's private file policy. On failure, set the caller's error.
bool check_token_access(const std::string& path, std::string* err);
bool write_private_file(const std::string& path, const std::string& text, std::string* err);

}
