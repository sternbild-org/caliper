// CMake selects this private socket interface for the Winsock transport.
#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cstdint>
#include <string>

namespace caliper_net::sockets {

using sock_t = SOCKET;
using pollfd_t = WSAPOLLFD;
constexpr sock_t invalid_socket = INVALID_SOCKET;
constexpr int shutdown_write = SD_SEND;

inline void net_init() {
    // WSAPoll requires Winsock 2.2. Each process starts it once.
    static const bool ok = [] {
        WSADATA d;
        return ::WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    (void)ok;
}

inline void close_socket(sock_t fd) { ::closesocket(fd); }
inline int socket_error() { return ::WSAGetLastError(); }
inline std::string sock_error_text(int e) { return "socket error " + std::to_string(e); }
inline bool would_block(int e) { return e == WSAEWOULDBLOCK; }
inline bool in_progress(int e) { return would_block(e) || e == WSAEINPROGRESS; }
inline bool interrupted(int e) { return e == WSAEINTR; }

inline bool peer_reset(int e) {
    return e == WSAECONNRESET || e == WSAECONNABORTED || e == WSAESHUTDOWN ||
           e == WSAENOTCONN || e == WSAETIMEDOUT;
}

inline int poll_sockets(pollfd_t* fds, size_t n, int timeout) {
    return ::WSAPoll(fds, static_cast<ULONG>(n), timeout);
}

inline sock_t poll_handle(sock_t fd, short events) {
    // WSAPoll rejects entries without requested events. Omit idle peers.
    return events ? fd : invalid_socket;
}

inline bool set_nonblocking(sock_t fd) {
    u_long on = 1;
    return ::ioctlsocket(fd, FIONBIO, &on) == 0;
}

inline void prepare_listener(sock_t fd) {
    // SO_REUSEADDR would allow another process to take this address.
    BOOL exclusive = TRUE;
    ::setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
}

inline void suppress_sigpipe(sock_t) {}  // Winsock reports disconnects as errors.

inline long long sock_send(sock_t fd, const uint8_t* p, size_t n) {
    // Winsock takes a signed int length. Longer buffers need multiple sends.
    return ::send(fd, reinterpret_cast<const char*>(p), static_cast<int>(std::min<size_t>(n, 1u << 30)), 0);
}

inline long long sock_recv(sock_t fd, uint8_t* p, size_t n) {
    return ::recv(fd, reinterpret_cast<char*>(p), static_cast<int>(n), 0);
}

inline size_t sock_available(sock_t fd) {
    u_long bytes = 0;
    return ::ioctlsocket(fd, FIONREAD, &bytes) == 0 ? bytes : 0;
}

}  // namespace caliper_net::sockets
