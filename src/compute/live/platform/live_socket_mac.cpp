#include "compute/live/platform/live_socket.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace caliper_live {

const int kNoSignal = 0;       // prepare_socket() sets SO_NOSIGPIPE on each socket instead
const int kReceiveFlags = 0;   // the descriptor gets its flag after the call
const bool kWaitingViewerStays = false;   // the kernel ends the connection of that viewer

bool prepare_socket(int fd) {
    const int one = 1;
    return setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one) == 0;
}

bool socket_peer(int fd, uid_t* user, int32_t* pid) {
    gid_t group = 0;
    pid_t process = 0;
    socklen_t size = sizeof process;
    if (getpeereid(fd, user, &group) != 0) return false;
    if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &process, &size) != 0) process = 0;
    *pid = (int32_t)process;
    return true;
}

}  // namespace caliper_live
