// The caller stops the child process group before it collects the exit status of the child.
#pragma once

#include "core/platform/process_exit.h"
#include "core/platform/subprocess.h"

#include <cerrno>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>

namespace caliper {

// The caller still owns the child. Reap it last to keep the group ID
// reserved until every signal has gone to the original group.
inline void stop_group(pid_t pid) {
    if (pid <= 0) return;
    const int fd = process_exit_fd(pid);
    if (kill(-pid, SIGTERM) == 0) {
        if (fd >= 0) {
            pollfd exited{fd, POLLIN, 0};
            const int grace = caliper_builder::acp::RunLimits{}.kill_grace_ms;
            while (poll(&exited, 1, grace) < 0 && errno == EINTR) {}
        }
        // The leader can exit while a descendant ignores the request.
        kill(-pid, SIGKILL);
    }
    if (fd >= 0) close(fd);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
}

}  // namespace caliper
