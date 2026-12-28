// Read fields from a borrowed message on the caller's thread.
// An absent field or a type mismatch gives the caller's fallback.
#pragma once

#include "protocol/net/json.h"

#include <cstdint>
#include <string>

namespace caliper_live {

inline std::string str_or(const caliper_net::Json* j, const char* fallback) {
    return j && j->is_string() ? j->as_string() : std::string(fallback);
}

inline int64_t int_or(const caliper_net::Json* j, int64_t fallback) {
    int64_t v = 0;
    return j && j->get_i64(&v) ? v : fallback;
}

}  // namespace caliper_live
