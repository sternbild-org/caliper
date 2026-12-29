// The caller can monitor a file descriptor for the exit of a process.
#pragma once

#ifdef __APPLE__
#include "protocol/base/process_exit_mac.h"
#else
#include <sys/syscall.h>
#include <unistd.h>

namespace caliper {
inline int process_exit_fd(pid_t pid) {
    return static_cast<int>(syscall(SYS_pidfd_open, pid, 0));
}
}  // namespace caliper
#endif
