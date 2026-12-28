// Read fields from a borrowed message on the caller's thread.
// An absent field or a type mismatch gives the caller's fallback.
#pragma once

#include "protocol/net/json.h"

#include <string>

namespace caliper_live {

inline std::string str_or(const caliper_net::Json* j, const char* fallback) {
    return j && j->is_string() ? j->as_string() : std::string(fallback);
}

}  // namespace caliper_live
