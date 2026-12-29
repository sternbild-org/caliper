// The Alive fixtures supply timestamps in nanoseconds.
#pragma once

#include <cstdint>

namespace alive_test {

inline constexpr std::int64_t kNsPerMs = 1'000'000LL;
inline constexpr std::int64_t kNsPerSec = 1'000'000'000LL;

}  // namespace alive_test
