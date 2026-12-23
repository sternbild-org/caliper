#pragma once
// A client of GET /v0/mcp/connection. The app gives the answer of a command
// only to the connection that sent it, and the token of api.json identifies
// none. The connection lasts as long as this object, because the end of its
// socket revokes the private token.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdint>
#include <stdexcept>
#include <string>

namespace caliper_test {

class McpConnection {
public:
    McpConnection(std::uint16_t port, const std::string& shared_token) : fd_(::socket(AF_INET, SOCK_STREAM, 0)) {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        const std::string request = "GET /v0/mcp/connection HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
                                    "\r\nAuthorization: Bearer " + shared_token + "\r\n\r\n";
        if (fd_ >= 0 && ::connect(fd_, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 &&
            ::send(fd_, request.data(), request.size(), 0) == static_cast<ssize_t>(request.size()))
            token_ = read_token();
        if (token_.empty()) {
            if (fd_ >= 0) ::close(fd_);
            throw std::runtime_error("The app opened no MCP connection.");
        }
    }
    ~McpConnection() { ::close(fd_); }
    McpConnection(const McpConnection&) = delete;
    McpConnection& operator=(const McpConnection&) = delete;

    const std::string& token() const { return token_; }

private:
    // The server keeps the socket open, thus the length of the body, and not
    // the end of the stream, ends the read.
    std::string read_token() const {
        static const std::string kLength = "Content-Length: ";
        std::string text;
        char buffer[4096];
        for (;;) {
            const ssize_t n = ::recv(fd_, buffer, sizeof buffer, 0);
            if (n <= 0) return {};
            text.append(buffer, static_cast<std::size_t>(n));
            const auto body = text.find("\r\n\r\n");
            const auto length = text.find(kLength);
            if (body == std::string::npos) continue;
            if (text.find(" 200 ") > body || length > body) return {};
            const auto size = std::stoul(text.substr(length + kLength.size()));
            if (text.size() - body - 4 >= size) return text.substr(body + 4, size);
        }
    }

    int fd_;
    std::string token_;
};

}  // namespace caliper_test
