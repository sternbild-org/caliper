#include "agent/mcp/platform/transport.h"
#include "protocol/caliper_codes.gen.h"
#include "core/jobs/progress_watchdog.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>

#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace caliper_builder::mcp {

void HttpConnection::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
}

namespace transport {
namespace {

using Clock = std::chrono::steady_clock;

struct Fd {
    int fd = -1;
    ~Fd() {
        if (fd >= 0) ::close(fd);
    }
};

std::string where_of(int port) { return "127.0.0.1:" + std::to_string(port); }

int ms_left(Clock::time_point deadline) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    return left <= 0 ? 0 : int(std::min<long long>(left, 1 << 30));
}

// Parses a response head (without the blank line). False with a message.
}  // namespace

HttpResponse exchange(int port, const HttpRequest& request, const HttpLimits& limits,
                      const std::atomic<bool>* cancel, int* hold, const std::atomic<bool>* closing) {
    HttpResponse out;
    const std::string where = where_of(port);
    const auto start = Clock::now();
    const bool has_total_cap = limits.total_timeout_ms > 0;
    const auto deadline =
        has_total_cap ? start + std::chrono::milliseconds(limits.total_timeout_ms) : Clock::time_point::max();
    caliper_host::ProgressWatchdog watchdog(static_cast<int64_t>(std::max(1, limits.read_timeout_ms)));
    auto cancelled = [&] { return (cancel && cancel->load()) || (closing && closing->load()); };
    auto fail = [&](const char* code, std::string message) {
        out.error = {code, std::move(message), where};
        return out;
    };

    // The request bytes.
    std::string wire;
    wire.reserve(256 + request.body.size());
    wire += request.method + " " + request.target + " HTTP/1.1\r\n";
    wire += "Host: 127.0.0.1:" + std::to_string(port) + "\r\n";
    wire += hold ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    for (const auto& h : request.headers) wire += h.name + ": " + h.value + "\r\n";
    if (!request.body.empty() || request.method == "POST" || request.method == "PUT")
        wire += "Content-Length: " + std::to_string(request.body.size()) + "\r\n";
    wire += "\r\n";
    wire += request.body;

    Fd sock;
    sock.fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (sock.fd < 0) return fail(caliper_codes::kHttpConnectFailed, std::string("No socket: ") + std::strerror(errno) + ".");
    (void)fcntl(sock.fd, F_SETFD, FD_CLOEXEC);
    const int fl = fcntl(sock.fd, F_GETFL);
    if (fl < 0 || fcntl(sock.fd, F_SETFL, fl | O_NONBLOCK) != 0)
        return fail(caliper_codes::kHttpConnectFailed, "The socket cannot be made non-blocking.");
#ifdef SO_NOSIGPIPE
    {
        int one = 1;
        (void)setsockopt(sock.fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    }
#endif
#ifdef MSG_NOSIGNAL
    const int send_flags = MSG_NOSIGNAL;
#else
    const int send_flags = 0;
#endif

    // Shorter socket polls detect cancellation sooner but wake the thread more often.
    constexpr int kCancelPollMs = 100;

    // Connect.
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::connect(sock.fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        if (errno == ECONNREFUSED) return fail(caliper_codes::kHttpConnectRefused, "Nothing listens on " + where + ".");
        if (errno != EINPROGRESS && errno != EINTR)
            return fail(caliper_codes::kHttpConnectFailed, "The connection to " + where + " failed: " + std::strerror(errno) + ".");
        auto connect_deadline = start + std::chrono::milliseconds(std::max(1, limits.connect_timeout_ms));
        if (has_total_cap) connect_deadline = std::min(deadline, connect_deadline);
        for (;;) {
            if (cancelled()) return fail(caliper_codes::kHttpCancelled, "The request was cancelled.");
            const int left = ms_left(connect_deadline);
            if (left == 0) return fail(caliper_codes::kHttpConnectTimeout, "No connection to " + where + " in time.");
            pollfd p{sock.fd, POLLOUT, 0};
            const int r = ::poll(&p, 1, std::min(left, kCancelPollMs));
            if (r < 0 && errno != EINTR) return fail(caliper_codes::kHttpConnectFailed, std::string("poll failed: ") + std::strerror(errno) + ".");
            if (r > 0) break;
        }
        int soerr = 0;
        socklen_t len = sizeof soerr;
        if (getsockopt(sock.fd, SOL_SOCKET, SO_ERROR, &soerr, &len) != 0) soerr = errno;
        if (soerr == ECONNREFUSED) return fail(caliper_codes::kHttpConnectRefused, "Nothing listens on " + where + ".");
        if (soerr != 0)
            return fail(caliper_codes::kHttpConnectFailed, "The connection to " + where + " failed: " + std::strerror(soerr) + ".");
    }
    watchdog.touch();

    // Send. A server may answer early and close (a refusal); then the answer is
    // still read below.
    std::size_t sent = 0;
    bool send_broken = false;
    while (sent < wire.size()) {
        if (cancelled()) return fail(caliper_codes::kHttpCancelled, "The request was cancelled.");
        int wait_ms = kCancelPollMs;
        if (has_total_cap) {
            const int left_total = ms_left(deadline);
            if (left_total == 0) return fail(caliper_codes::kHttpTimeout, "The request to " + where + " was not sent in time.");
            wait_ms = std::min(wait_ms, left_total);
        }
        if (watchdog.expired()) return fail(caliper_codes::kHttpTimeout, "Sending the request to " + where + " stalled.");
        wait_ms = std::min(wait_ms, static_cast<int>(std::clamp<int64_t>(watchdog.remaining_ms(), 1, kCancelPollMs)));
        pollfd p{sock.fd, POLLOUT, 0};
        const int r = ::poll(&p, 1, wait_ms);
        if (r < 0) {
            if (errno == EINTR) continue;
            return fail(caliper_codes::kHttpIoError, std::string("poll failed: ") + std::strerror(errno) + ".");
        }
        if (r == 0) continue;
        const ssize_t n = ::send(sock.fd, wire.data() + sent, wire.size() - sent, send_flags);
        if (n > 0) {
            sent += std::size_t(n);
            watchdog.touch(static_cast<uint64_t>(n));
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            continue;
        } else {
            send_broken = true;
            break;
        }
    }
    // The writing side stays open: a server may take an early end of input for a
    // client that has gone away and drop the request.

    // Read until the server closes.
    std::string buf;
    std::size_t head_end = std::string::npos;   // the index after the blank line
    long long declared = -1;
    bool head_parsed = false;
    bool eof = false;
    bool reset = false;
    char chunk[16384];
    while (!eof) {
        if (cancelled()) return fail(caliper_codes::kHttpCancelled, "The request was cancelled.");
        int wait_ms = kCancelPollMs;
        if (has_total_cap) {
            const int left_total = ms_left(deadline);
            if (left_total == 0) return fail(caliper_codes::kHttpTimeout, "No complete answer from " + where + " in time.");
            wait_ms = std::min(wait_ms, left_total);
        }
        // Silence is normal until the first event. Once the response starts,
        // the transport must still complete that response.
        if (!limits.follow_events || !buf.empty()) {
            if (watchdog.expired()) return fail(caliper_codes::kHttpReadTimeout, "The answer from " + where + " stalled.");
            wait_ms = std::min<int64_t>(wait_ms, watchdog.remaining_ms());
        }
        pollfd p{sock.fd, POLLIN, 0};
        const int r = ::poll(&p, 1, wait_ms);
        if (r < 0) {
            if (errno == EINTR) continue;
            return fail(caliper_codes::kHttpIoError, std::string("poll failed: ") + std::strerror(errno) + ".");
        }
        if (r == 0) continue;
        const ssize_t n = ::recv(sock.fd, chunk, sizeof chunk, 0);
        if (n == 0) {
            eof = true;
            break;
        }
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            if (errno == ECONNRESET) {
                reset = true;
                break;
            }
            return fail(caliper_codes::kHttpIoError, std::string("Reading the answer failed: ") + std::strerror(errno) + ".");
        }
        watchdog.touch(static_cast<uint64_t>(n));
        buf.append(chunk, std::size_t(n));
        if (!head_parsed) {
            head_end = buf.find("\r\n\r\n");
            if (head_end == std::string::npos) {
                if (buf.size() > limits.max_head_bytes)
                    return fail(caliper_codes::kHttpTooLarge, "The response head exceeds " + std::to_string(limits.max_head_bytes) + " bytes.");
                continue;
            }
            if (head_end > limits.max_head_bytes)
                return fail(caliper_codes::kHttpTooLarge, "The response head exceeds " + std::to_string(limits.max_head_bytes) + " bytes.");
            std::string why;
            if (!parse_head(buf.substr(0, head_end), limits, &out, &why))
                return fail(caliper_codes::kHttpBadResponse, "The response from " + where + " is malformed: " + why + ".");
            head_end += 4;
            head_parsed = true;
            if (!out.header("transfer-encoding").empty())
                return fail(caliper_codes::kHttpBadResponse, "The response uses a transfer coding, which this client does not take.");
            declared = content_length(out);
            if (declared == -2) return fail(caliper_codes::kHttpBadResponse, "The response has a malformed Content-Length.");
            if (declared >= 0 && std::size_t(declared) > limits.max_body_bytes)
                return fail(caliper_codes::kHttpTooLarge, "The response body exceeds " + std::to_string(limits.max_body_bytes) + " bytes.");
        }
        const std::size_t body_now = buf.size() - head_end;
        if (hold && out.status == 200 && declared >= 0 && body_now == std::size_t(declared) &&
            out.header("connection") == "keep-alive") {
            if (*hold >= 0) ::close(*hold);
            *hold = sock.fd;
            sock.fd = -1;
            break;
        }
        if (body_now > limits.max_body_bytes)
            return fail(caliper_codes::kHttpTooLarge, "The response body exceeds " + std::to_string(limits.max_body_bytes) + " bytes.");
        if (declared >= 0 && body_now > std::size_t(declared))
            return fail(caliper_codes::kHttpBadResponse, "The response holds more bytes than its Content-Length.");
    }

    if (!head_parsed) {
        if (buf.empty() && (reset || send_broken))
            return fail(caliper_codes::kHttpIoError, "The connection to " + where + " was closed before an answer.");
        return fail(caliper_codes::kHttpBadResponse, buf.empty() ? "The server closed the connection without an answer."
                                                     : "The response ended inside its head.");
    }
    out.body = buf.substr(head_end);
    if (declared >= 0 && out.body.size() != std::size_t(declared)) {
        if (reset) return fail(caliper_codes::kHttpIoError, "The connection was reset before the whole body arrived.");
        return fail(caliper_codes::kHttpBadResponse, "The response body is shorter than its Content-Length.");
    }
    if (out.status < 200) return fail(caliper_codes::kHttpBadResponse, "An interim (1xx) response was not expected.");
    if (out.status >= 300 && out.status < 400) {
        out.body.clear();
        return fail(caliper_codes::kHttpRedirect, "The server answered with a redirect (" + std::to_string(out.status) +
                                         "), which this client does not follow.");
    }
    return out;
}
}  // namespace transport
}  // namespace caliper_builder::mcp
