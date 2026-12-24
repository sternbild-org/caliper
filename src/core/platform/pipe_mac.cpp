#include "core/platform/fd_io.h"
#include <fcntl.h>
#include <unistd.h>
namespace caliper_builder::acp::detail {
bool make_pipe(int fds[2]) {
    if (pipe(fds) != 0) return false;
    if (!set_cloexec(fds[0]) || !set_cloexec(fds[1])) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    return true;
}
}
