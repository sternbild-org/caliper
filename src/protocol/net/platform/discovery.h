#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace caliper_net {

// Check access before the hub reads a token.
bool check_token_access(const std::string& path, std::string* err);

}
