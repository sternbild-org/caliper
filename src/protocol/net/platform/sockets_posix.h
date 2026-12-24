// CMake selects this private socket interface for the POSIX transport.
#pragma once

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>

namespace caliper_net::sockets {

using sock_t = int;
using pollfd_t = struct pollfd;
constexpr sock_t invalid_socket = -1;
constexpr int shutdown_write = SHUT_WR;

inline void net_init() {}  // POSIX sockets need no process initialization.
inline void close_socket(sock_t fd) { ::close(fd); }
inline int socket_error() { return errno; }
inline std::string sock_error_text(int e) { return std::strerror(e); }
inline bool would_block(int e) { return e == EAGAIN || e == EWOULDBLOCK; }
inline bool in_progress(int e) { return e == EINPROGRESS; }
inline bool interrupted(int e) { return e == EINTR; }

inline bool peer_reset(int e) {
    return e == EPIPE || e == ECONNRESET || e == ENOTCONN || e == ETIMEDOUT;
}

inline int poll_sockets(pollfd_t* fds, size_t n, int timeout) {
    return ::poll(fds, static_cast<nfds_t>(n), timeout);
}

inline sock_t poll_handle(sock_t fd, short) {
    // poll reports a hang-up even when the peer requests no other events.
    return fd;
}

inline bool set_nonblocking(sock_t fd) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    return flags >= 0 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

inline void prepare_listener(sock_t fd) {
    int on = 1;  // Let a restarted server take its port back at once.
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
}

inline void suppress_sigpipe(sock_t fd) {
#ifdef SO_NOSIGPIPE
    int on = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#else
    (void)fd;  // The send call suppresses SIGPIPE on this socket API.
#endif
}

inline long long sock_send(sock_t fd, const uint8_t* p, size_t n) {
#ifdef MSG_NOSIGNAL
    return ::send(fd, p, n, MSG_NOSIGNAL);
#else
    return ::send(fd, p, n, 0);  // The socket already has SO_NOSIGPIPE.
#endif
}

inline long long sock_recv(sock_t fd, uint8_t* p, size_t n) {
    return ::recv(fd, p, n, 0);
}

inline size_t sock_available(sock_t fd) {
    int bytes = 0;
    int result;
    do {
        result = ::ioctl(fd, FIONREAD, &bytes);
    } while (result < 0 && interrupted(socket_error()));
    return result == 0 && bytes > 0 ? static_cast<size_t>(bytes) : 0;
}

}  // namespace caliper_net::sockets
