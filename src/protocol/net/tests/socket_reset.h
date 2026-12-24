#pragma once

#include <poll.h>

#include <thread>

namespace caliper_test {

// Keep the peer's final frame unread until the next write can see the reset.
// POLLOUT selects the write side. A read event would also report the pending frame.
inline bool wait_for_reset(int fd) {
    pollfd peer{fd, POLLOUT, 0};
    while (::poll(&peer, 1, -1) == 1) {
        if (peer.revents & (POLLHUP | POLLERR)) return true;
        std::this_thread::yield();
    }
    return false;
}

}  // namespace caliper_test
