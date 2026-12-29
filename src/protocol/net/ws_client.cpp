// The WebSocket client drives one connection from its poll loop.
#include "protocol/net/ws_client.h"

#include "caliper_net_sockets.h"
#include "protocol/net/ws_connection.h"
#include "protocol/net/ws_poll.h"
#include "protocol/net/ws_url.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace caliper_net {
using namespace sockets;

namespace {

// Numeric IPv4 or "localhost" (127.0.0.1); no name resolution on purpose.
bool resolve_ipv4(const std::string& host, in_addr* out) {
    const std::string h = host == "localhost" ? "127.0.0.1" : host;
    return ::inet_pton(AF_INET, h.c_str(), out) == 1;
}

}  // namespace

Client::Client(Options opt) : opt_(opt), waker_(std::make_unique<Waker>()) { net_init(); }

Client::~Client() = default;

bool Client::connect(const std::string& url, std::string* err, const std::string& origin,
                     const std::vector<std::pair<std::string, std::string>>& extra_headers,
                     int connect_timeout_ms) {
    if (conn_ && !conn_->dead()) {
        *err = "already connected";
        return false;
    }
    conn_.reset();
    WsUrl u;
    if (!parse_ws_url(url, &u, err)) return false;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(u.port);
    if (!resolve_ipv4(u.host, &a.sin_addr)) {
        *err = "URL host must be a numeric IPv4 address or localhost: " + u.host;
        return false;
    }
    const sock_t fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd == invalid_socket) {
        *err = "socket: " + sock_error_text(socket_error());
        return false;
    }
    if (!set_nonblocking(fd)) {
        *err = "non-blocking socket: " + sock_error_text(socket_error());
        close_socket(fd);
        return false;
    }
    tune_socket(fd);
    conn_ = std::make_unique<Conn>(1, fd, Conn::Role::Client, opt_);
    if (connect_timeout_ms >= 0) conn_->set_deadline(monotonic_ms() + (uint64_t)std::max(1, connect_timeout_ms));
    const int r = ::connect(fd, (sockaddr*)&a, sizeof a);
    if (r != 0) {
        const int e = socket_error();
        if (!in_progress(e)) {
            *err = "connect " + u.host + ":" + std::to_string(u.port) + ": " + sock_error_text(e);
            conn_.reset();
            return false;
        }
    }
    conn_->client_start(r == 0, u, origin, extra_headers);
    return true;
}

Client::State Client::state() const {
    if (!conn_) return State::Idle;
    switch (conn_->phase()) {
        case Conn::Phase::Connecting: return State::Connecting;
        case Conn::Phase::AwaitUpgrade: return State::Handshake;
        case Conn::Phase::Open: return State::Open;
        case Conn::Phase::Closing:
        case Conn::Phase::Flush: return State::Closing;
        default: return State::Closed;
    }
}

std::vector<Event> Client::poll(int timeout_ms) {
    std::vector<Event> ev;
    ev.swap(pending_);
    if (!conn_ || conn_->dead()) {
        if (ev.empty() && timeout_ms != 0) {
            // Nothing to watch but the waker.
            wait_round(waker_.get(), -1, false, {}, timeout_ms);
            waker_->drain();
        }
        return ev;
    }
    uint64_t now = monotonic_ms();
    conn_->flush(ev);
    std::vector<Conn*> list;
    if (!conn_->dead()) list.push_back(conn_.get());
    const int wait = ev.empty() ? clamp_timeout(timeout_ms, now, conn_->deadline()) : 0;
    const std::vector<short> rev = wait_round(waker_.get(), -1, false, list, wait);
    if (rev[0]) waker_->drain();
    if (!list.empty() && rev[2]) conn_->on_poll(rev[2], ev);
    now = monotonic_ms();
    conn_->on_timer(now, ev);
    return ev;
}

void Client::wake() { waker_->wake(); }

bool Client::send(const void* data, size_t n, bool binary) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    return send(std::make_shared<const Bytes>(p, p + n), binary);
}

bool Client::send(SharedBytes msg, bool binary) {
    return conn_ && conn_->send_message(std::move(msg), binary);
}

bool Client::send(SharedBytes msg, const std::shared_ptr<SendReceipt>& receipt) {
    return conn_ && conn_->send_message(std::move(msg), true, receipt);
}

bool Client::ping(const std::string& payload) {
    return conn_ && payload.size() <= 125 && conn_->send_control(0x9, payload, true);
}

void Client::close(uint16_t code, const std::string& reason, SharedBytes bye) {
    if (conn_) conn_->close(code, reason, false, pending_, bye);
}

void Client::abort(uint16_t code, const std::string& reason, SharedBytes bye) {
    if (conn_) conn_->abort(code, reason, bye, pending_);
}

size_t Client::queued_bytes() const { return conn_ ? conn_->queued_bytes() : 0; }

uint64_t Client::last_input_ms() const { return conn_ ? conn_->last_input_ms() : 0; }

std::shared_ptr<const InputReceipt> Client::snapshot_input() {
    return conn_ ? conn_->snapshot_input() : nullptr;
}

}  // namespace caliper_net
