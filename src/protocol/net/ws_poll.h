// The socket poll reports ready sockets in caller order and accepts a wake signal from another thread.
#pragma once

#include "caliper_net_sockets.h"

#include <cstdint>
#include <vector>

namespace caliper_net {

// A UDP socket on 127.0.0.1 connected to itself: wake() sends one datagram, a
// waiting poll() sees it readable. The same code works with Winsock.
class Waker {
public:
    Waker();
    ~Waker();
    sockets::sock_t fd() const { return fd_; }
    void wake();
    void drain();

private:
    sockets::sock_t fd_ = sockets::invalid_socket;
};

class SocketPoll {
public:
    SocketPoll(Waker* waker, intptr_t listen_fd, bool listen_ready, size_t connections);
    void add(sockets::sock_t fd, short events);
    std::vector<short> wait(int timeout_ms);

private:
    std::vector<sockets::pollfd_t> fds;
};

int clamp_timeout(int timeout_ms, uint64_t now, uint64_t deadline);

}  // namespace caliper_net
