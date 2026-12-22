#include "app/builder/platform/install.h"
#include <csignal>
#include <sys/types.h>

namespace caliper_host {
void end_child(std::int64_t pid) {
    if (pid <= 0) return;
    ::kill(-(pid_t)pid, SIGKILL);   // its own process group
    ::kill((pid_t)pid, SIGKILL);
}
}
