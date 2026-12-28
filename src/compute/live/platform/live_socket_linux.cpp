#include "compute/live/platform/live_socket.h"

#include <sys/socket.h>

namespace caliper_live {

const int kNoSignal = MSG_NOSIGNAL;
const int kReceiveFlags = MSG_CMSG_CLOEXEC;
const bool kWaitingViewerStays = true;

bool prepare_socket(int) { return true; }

bool socket_peer(int fd, uid_t* user, int32_t* pid) {
    struct ucred peer{};
    socklen_t size = sizeof peer;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0) return false;
    *user = peer.uid;
    *pid = (int32_t)peer.pid;
    return true;
}

}  // namespace caliper_live
