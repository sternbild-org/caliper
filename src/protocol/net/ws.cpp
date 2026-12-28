// The server and client drive their WebSocket connections from the caller thread.
#include "protocol/net/ws.h"

#include "caliper_net_sockets.h"
#include "protocol/net/ws_connection.h"
#include "protocol/net/ws_handshake.h"
#include "protocol/net/ws_poll.h"
#include "protocol/net/ws_url.h"

#include <algorithm>
#include <chrono>
#include <iterator>

namespace caliper_net {
using namespace sockets;
using ws_handshake::status_text;

uint64_t monotonic_ms() {
    using namespace std::chrono;
    return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

namespace {

// Numeric IPv4 or "localhost" (127.0.0.1); no name resolution on purpose.
bool resolve_ipv4(const std::string& host, in_addr* out) {
    const std::string h = host == "localhost" ? "127.0.0.1" : host;
    return ::inet_pton(AF_INET, h.c_str(), out) == 1;
}

}  // namespace

// ---- Server -----------------------------------------------------------------------------

Server::Server(Options opt) : opt_(opt), waker_(std::make_unique<Waker>()) { net_init(); }

Server::~Server() {
    conns_.clear();
    if (listen_fd_ != -1) close_socket((sock_t)listen_fd_);
}

bool Server::listening() const { return listen_fd_ != -1; }

bool Server::listen(uint16_t port, std::string* err, const std::string& host) {
    if (listen_fd_ != -1) {
        *err = "already listening on port " + std::to_string(port_);
        return false;
    }
    in_addr ip{};
    if (::inet_pton(AF_INET, host.c_str(), &ip) != 1) {
        *err = "not a numeric IPv4 address: " + host;
        return false;
    }
    sock_t fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd == invalid_socket) {
        *err = "socket: " + sock_error_text(socket_error());
        return false;
    }
    prepare_listener(fd);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr = ip;
    a.sin_port = htons(port);
    if (::bind(fd, (sockaddr*)&a, sizeof a) != 0) {
        *err = "bind " + host + ":" + std::to_string(port) + ": " + sock_error_text(socket_error());
        close_socket(fd);
        return false;
    }
    if (::listen(fd, 128) != 0 || !set_nonblocking(fd)) {
        *err = "listen: " + sock_error_text(socket_error());
        close_socket(fd);
        return false;
    }
    socklen_t len = sizeof a;
    ::getsockname(fd, (sockaddr*)&a, &len);
    port_ = ntohs(a.sin_port);
    listen_fd_ = (intptr_t)fd;
    return true;
}

void Server::wake() { waker_->wake(); }

Conn* Server::find(ConnId c) const {
    auto it = conns_.find(c);
    return it == conns_.end() || it->second->dead() ? nullptr : it->second.get();
}

std::vector<Event> Server::poll(int timeout_ms) {
    std::vector<Event> ev;
    ev.swap(pending_);
    uint64_t now = monotonic_ms();
    // Write what was queued since the last poll before waiting.
    std::vector<Conn*> list;
    uint64_t next_deadline = 0;
    for (auto& kv : conns_) {
        Conn* c = kv.second.get();
        c->flush(ev);
        if (!c->dead()) {
            list.push_back(c);
            if (c->deadline() && (!next_deadline || c->deadline() < next_deadline)) next_deadline = c->deadline();
        }
    }
    const int wait = ev.empty() && list.size() == conns_.size()
        ? clamp_timeout(timeout_ms, now, next_deadline) : 0;
    const bool can_accept = listen_fd_ != -1;
    const std::vector<short> rev = wait_round(waker_.get(), listen_fd_, can_accept, list, wait);
    if (rev[0]) waker_->drain();
    if (can_accept && (rev[1] & POLLIN)) {
        for (;;) {
            sockaddr_in a{};
            socklen_t len = sizeof a;
            const sock_t fd = ::accept((sock_t)listen_fd_, (sockaddr*)&a, &len);
            if (fd == invalid_socket) break;
            if (conns_.size() >= opt_.max_connections || !set_nonblocking(fd)) {
                close_socket(fd);
                continue;
            }
            tune_socket(fd);
            auto c = std::make_unique<Conn>(next_id_++, fd, Conn::Role::Server, opt_);
            c->server_start();
            conns_.emplace(c->id(), std::move(c));
        }
    }
    for (size_t i = 0; i < list.size(); ++i)
        if (rev[i + 2]) list[i]->on_poll(rev[i + 2], ev);
    now = monotonic_ms();
    for (auto& kv : conns_) kv.second->on_timer(now, ev);
    for (auto it = conns_.begin(); it != conns_.end();) {
        if (it->second->dead()) it = conns_.erase(it);
        else ++it;
    }
    return ev;
}

bool Server::accept(ConnId c, const std::vector<std::pair<std::string, std::string>>& extra) {
    Conn* k = find(c);
    return k && k->accept(extra, pending_);   // Open is reported by the next poll
}

bool Server::respond(ConnId c, int status, const std::string& content_type, const std::string& body,
                     const std::vector<std::pair<std::string, std::string>>& extra, bool hold) {
    Conn* k = find(c);
    return k && k->respond(status, content_type, body, extra, hold);
}

void Server::watch_end(ConnId c) {
    if (Conn* k = find(c)) k->watch_end();
}

bool Server::reject(ConnId c, int status) {
    return respond(c, status, "text/plain; charset=utf-8",
                   std::to_string(status) + " " + status_text(status) + "\n");
}

bool Server::send(ConnId c, SharedBytes msg, bool binary) {
    Conn* k = find(c);
    return k && k->send_message(std::move(msg), binary);
}

bool Server::send(ConnId c, SharedBytes msg, const std::shared_ptr<SendReceipt>& receipt) {
    Conn* k = find(c);
    return k && k->send_message(std::move(msg), true, receipt);
}

bool Server::send(ConnId c, const void* data, size_t n, bool binary) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    return send(c, std::make_shared<const Bytes>(p, p + n), binary);
}

bool Server::send(ConnId c, Bytes prefix, SharedBytes body, size_t offset, size_t length) {
    Conn* k = find(c);
    return k && k->send_prefixed(std::move(prefix), std::move(body), offset, length);
}

bool Server::ping(ConnId c, const std::string& payload) {
    Conn* k = find(c);
    return k && payload.size() <= 125 && k->send_control(0x9, payload, true);
}

void Server::close(ConnId c, uint16_t code, const std::string& reason, SharedBytes bye) {
    if (Conn* k = find(c)) k->close(code, reason, false, pending_, bye);
}

void Server::abort(ConnId c, uint16_t code, const std::string& reason, SharedBytes bye) {
    if (Conn* k = find(c)) k->abort(code, reason, bye, pending_);
}

void Server::abort_shutdown() {
    abort_shutdown_ = true;
    wake();
}

size_t Server::queued_bytes(ConnId c) const {
    const Conn* k = find(c);
    return k ? k->queued_bytes() : 0;
}

size_t Server::queued_messages(ConnId c) const {
    const Conn* k = find(c);
    return k ? k->queued_messages() : 0;
}

std::shared_ptr<const InputReceipt> Server::snapshot_input(ConnId c) {
    Conn* k = find(c);
    return k ? k->snapshot_input() : nullptr;
}

bool Server::is_open(ConnId c) const {
    const Conn* k = find(c);
    return k && k->phase() == Conn::Phase::Open;
}

std::vector<ConnId> Server::connection_ids() const {
    std::vector<ConnId> out;
    for (const auto& kv : conns_)
        if (!kv.second->dead() && kv.second->reported()) out.push_back(kv.first);
    return out;
}

const HttpRequest* Server::request(ConnId c) const {
    const Conn* k = find(c);
    return k && k->reported() ? &k->request() : nullptr;
}

std::vector<Event> Server::shutdown(uint16_t code, int timeout_ms) {
    if (listen_fd_ != -1) {
        close_socket((sock_t)listen_fd_);
        listen_fd_ = -1;
    }
    for (auto& kv : conns_) kv.second->shutdown(code, timeout_ms, pending_);
    std::vector<Event> out;
    while (!conns_.empty()) {
        if (abort_shutdown_) {
            for (auto& kv : conns_) kv.second->abort(code, "server shutting down", {}, pending_);
        }
        std::vector<Event> ev = poll(-1);
        out.insert(out.end(), std::make_move_iterator(ev.begin()), std::make_move_iterator(ev.end()));
    }
    out.insert(out.end(), std::make_move_iterator(pending_.begin()), std::make_move_iterator(pending_.end()));
    pending_.clear();
    return out;
}

// ---- Client -----------------------------------------------------------------------------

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
