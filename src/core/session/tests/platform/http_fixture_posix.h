// POSIX loopback fixture for tests of the command server.
#pragma once
#include "core/session/tests/helpers.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace session_test {

// The stand-in host reports API publication on stderr and each approval on stdout.
inline std::string host_line(caliper_builder::acp::Process& host, bool diagnostic = false) {
    std::string line;
    for (;;) {
        char byte;
        std::size_t got;
        const auto status = diagnostic ? host.read_stderr(&byte, 1, &got, -1) : host.read_stdout(&byte, 1, &got, -1);
        REQUIRE(status == caliper_builder::acp::IoStatus::ok);
        if (byte == '\n') return line;
        line += byte;
    }
}

inline void wait_for_api_file(caliper_builder::acp::Process& host, const std::string& path) {
    while (host_line(host, true).find(path) == std::string::npos) {}
    REQUIRE(fs::exists(path));
}

struct HttpReply {
    int status = 0;
    std::string head;
    std::string body;
    json json_body() const { return json::parse(body, nullptr, false); }
};

// The socket of a reply that keeps the connection open. Its end closes the connection.
struct HeldSocket {
    int fd = -1;
    HeldSocket() = default;
    HeldSocket(const HeldSocket&) = delete;
    HeldSocket& operator=(const HeldSocket&) = delete;
    ~HeldSocket() {
        if (fd >= 0) ::close(fd);
    }
};

// Whether `data` holds the head of a reply and all the bytes of its Content-Length.
inline bool whole_reply(const std::string& data) {
    const auto end = data.find("\r\n\r\n");
    if (end == std::string::npos) return false;
    static const std::string kLength = "\r\nContent-Length: ";
    const auto at = data.find(kLength);
    return at < end && data.size() - end - 4 >= std::strtoull(data.c_str() + at + kLength.size(), nullptr, 10);
}

// Sends raw bytes to 127.0.0.1:<port> and reads until the server closes.
// The default poll waits for socket data or close without a test time limit.
// With `close_write` false the client keeps its side open, as a slow client does.
// With `hold` the read ends with the reply, and `hold` keeps the connection.
inline HttpReply http_raw(int port, const std::string& request, int timeout_ms = -1, bool close_write = true,
                          HeldSocket* hold = nullptr) {
    HttpReply reply;
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return reply;
#ifdef SO_NOSIGPIPE
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return reply;
    }
    std::size_t sent = 0;
    while (sent < request.size()) {
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags |= MSG_NOSIGNAL;
#endif
        const ssize_t n = ::send(fd, request.data() + sent, request.size() - sent, flags);
        if (n <= 0) break;  // the server may answer before it reads everything
        sent += static_cast<std::size_t>(n);
    }
    if (close_write) ::shutdown(fd, SHUT_WR);
    std::string data;
    char buf[65536];
    while (!hold || !whole_reply(data)) {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, timeout_ms) <= 0) break;
        const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        data.append(buf, static_cast<std::size_t>(n));
    }
    if (hold) hold->fd = fd;
    else ::close(fd);
    const auto end = data.find("\r\n\r\n");
    if (end == std::string::npos) return reply;
    reply.head = data.substr(0, end);
    reply.body = data.substr(end + 4);
    if (reply.head.size() > 12) reply.status = std::atoi(reply.head.substr(9, 3).c_str());
    return reply;
}

inline HttpReply http(int port, const std::string& method, const std::string& path, const std::string& token,
                      const std::string& body = {}, const std::vector<std::string>& extra = {},
                      int timeout_ms = -1, bool close_write = false, HeldSocket* hold = nullptr) {
    std::string req = method + " " + path + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) + "\r\n";
    if (!token.empty()) req += "Authorization: Bearer " + token + "\r\n";
    for (const auto& h : extra) req += h + "\r\n";
    if (method == "POST") {
        req += "Content-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    }
    req += "\r\n" + body;
    // Content-Length ends the request. EOF would withdraw a follow before
    // the worker can send its end.
    return http_raw(port, req, timeout_ms, close_write, hold);
}


}  // namespace session_test
