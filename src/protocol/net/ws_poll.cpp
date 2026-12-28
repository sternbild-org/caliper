// The socket poll reports ready sockets in caller order and accepts a wake signal from another thread.
#include "protocol/net/ws_poll.h"

#include <algorithm>

namespace caliper_net {
using namespace sockets;

Waker::Waker() {
    net_init();
    fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd_ == invalid_socket) return;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    socklen_t len = sizeof a;
    if (::bind(fd_, (sockaddr*)&a, sizeof a) != 0 || ::getsockname(fd_, (sockaddr*)&a, &len) != 0 ||
        ::connect(fd_, (sockaddr*)&a, sizeof a) != 0 || !set_nonblocking(fd_)) {
        close_socket(fd_);
        fd_ = invalid_socket;
    }
}
Waker::~Waker() {
    if (fd_ != invalid_socket) close_socket(fd_);
}

void Waker::wake() {
    if (fd_ == invalid_socket) return;
    const uint8_t b = 1;
    (void)sock_send(fd_, &b, 1);
}
void Waker::drain() {
    uint8_t buf[64];
    for (int i = 0; i < 64; ++i)
        if (sock_recv(fd_, buf, sizeof buf) <= 0) break;
}

SocketPoll::SocketPoll(Waker* waker, intptr_t listen_fd, bool listen_ready, size_t connections) {
    fds.reserve(connections + 2);
    add(waker && waker->fd() != invalid_socket ? waker->fd() : invalid_socket, POLLIN);
    add(listen_ready ? (sock_t)listen_fd : invalid_socket, POLLIN);
}

void SocketPoll::add(sock_t fd, short events) {
    pollfd_t p{};
    p.fd = poll_handle(fd, events);
    p.events = events;
    fds.push_back(p);
}

std::vector<short> SocketPoll::wait(int timeout_ms) {
    // Entries with no socket are skipped by poll(2) when negative; WSAPoll
    // rejects them, so move them out of the array on every platform.
    std::vector<int> map;
    std::vector<pollfd_t> live;
    for (size_t i = 0; i < fds.size(); ++i) {
        if (fds[i].fd == invalid_socket) continue;
        map.push_back((int)i);
        live.push_back(fds[i]);
    }
    std::vector<short> rev(fds.size(), 0);
    if (live.empty()) return rev;
    int r;
    do {
        r = poll_sockets(live.data(), live.size(), timeout_ms);
    } while (r < 0 && interrupted(socket_error()));
    if (r <= 0) return rev;
    for (size_t i = 0; i < live.size(); ++i) rev[(size_t)map[i]] = live[i].revents;
    return rev;
}

int clamp_timeout(int timeout_ms, uint64_t now, uint64_t deadline) {
    if (deadline == 0) return timeout_ms;
    const int until = deadline <= now ? 0 : (int)std::min<uint64_t>(deadline - now, 1u << 30);
    return timeout_ms < 0 ? until : std::min(timeout_ms, until);
}

}  // namespace caliper_net
