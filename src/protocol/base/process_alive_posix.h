#pragma once
// The check of a living process on POSIX. The live sessions and the platform folder of `core` share it.

#include <cerrno>
#include <csignal>
#include <cstdint>

namespace caliper {

// Whether process `pid` exists, also one of another user.
inline bool pid_alive(std::int32_t pid) {
    if (pid <= 0) return false;
    return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno != ESRCH;
}

}  // namespace caliper
