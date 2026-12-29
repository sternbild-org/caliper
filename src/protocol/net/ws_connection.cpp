// The connection drives the HTTP exchange, frame reader and output queue for one peer.
#include "protocol/net/ws_connection.h"

#include "protocol/net/ws_frame.h"
#include "protocol/net/ws_handshake.h"
#include "protocol/net/ws_poll.h"

#include <algorithm>

namespace caliper_net {
using namespace sockets;
using ws_handshake::status_text;

namespace {

constexpr size_t kReadChunk = 64 * 1024;

}  // namespace

Conn::Conn(ConnId id, sock_t fd, Role role, const Options& opt)
    : id_(id), fd_(fd), role_(role), opt_(opt), reader_(role == Role::Server, opt),
      output_(role == Role::Client, opt), peer_close_timeout_ms_(opt.close_timeout_ms) {
    last_input_ms_ = monotonic_ms();
}

Conn::~Conn() { drop_socket(); }

void Conn::set_deadline(uint64_t t) { deadline_ms_ = t; }

uint64_t Conn::deadline() const {
    if (!deadline_ms_) return stalled_write_deadline_ms_;
    if (!stalled_write_deadline_ms_) return deadline_ms_;
    return std::min(deadline_ms_, stalled_write_deadline_ms_);
}

std::shared_ptr<const InputReceipt> Conn::snapshot_input() {
    if (phase_ != Phase::Open) return {};
    auto receipt = std::make_shared<InputReceipt>();
    receipt->remaining_ = sock_available(fd_);
    input_receipt_ = receipt;
    return receipt;
}

short Conn::interest() const {
    short ev = 0;
    if (phase_ == Phase::Connecting) return POLLOUT;
    if (phase_ == Phase::ReadHead || phase_ == Phase::ReadBody || phase_ == Phase::Held || phase_ == Phase::AwaitUpgrade ||
        phase_ == Phase::Open || phase_ == Phase::Closing)
        ev |= POLLIN;
    if (phase_ == Phase::Decide && watch_end_) ev |= POLLIN;
    if (!output_.empty()) ev |= POLLOUT;
    return ev;
}

void Conn::watch_end() { watch_end_ = phase_ == Phase::Decide; }

void Conn::server_start() {
    phase_ = Phase::ReadHead;
    deadline_ms_ = monotonic_ms() + (uint64_t)opt_.header_timeout_ms;
}

void Conn::client_start(bool connected, const WsUrl& u, const std::string& origin,
                        const std::vector<std::pair<std::string, std::string>>& extra) {
    reported_ = true;
    phase_ = connected ? Phase::AwaitUpgrade : Phase::Connecting;
    output_.queue_raw(exchange_.start(u, origin, extra));
}

void Conn::on_poll(short revents, std::vector<Event>& ev) {
    if (phase_ == Phase::Dead) return;
    if (phase_ == Phase::Connecting) {
        if (!(revents & (POLLOUT | POLLERR | POLLHUP))) return;
        int e = 0;
        socklen_t len = sizeof e;
        ::getsockopt(fd_, SOL_SOCKET, SO_ERROR, (char*)&e, &len);
        if (e != 0) {
            die(ev, kCloseAbnormal, "connect: " + sock_error_text(e));
            return;
        }
        phase_ = Phase::AwaitUpgrade;
        // Keep the opening deadline from connect(): TCP and upgrade share it.
    }
    if (revents & (POLLIN | POLLHUP | POLLERR)) {
        if (!reads()) {
            // Not reading: only notice that the peer went away.
            if (revents & (POLLHUP | POLLERR)) die(ev, kCloseAbnormal, "the peer closed the connection");
        } else {
            read_some(ev);
        }
    }
    if (phase_ != Phase::Dead) flush(ev);
}

void Conn::on_timer(uint64_t now, std::vector<Event>& ev) {
    if (phase_ != Phase::Dead && stalled_write_deadline_ms_ && now >= stalled_write_deadline_ms_) {
        die(ev, kCloseAbnormal, kCauseNotReading);
        return;
    }
    if (phase_ == Phase::Dead || deadline_ms_ == 0 || now < deadline_ms_) return;
    switch (phase_) {
        case Phase::Connecting: die(ev, kCloseAbnormal, "connect timed out"); break;
        case Phase::ReadHead: server_bad_head(408, ev); break;
        case Phase::ReadBody: server_bad_head(408, ev); break;
        case Phase::AwaitUpgrade: die(ev, kCloseAbnormal, "upgrade response timed out"); break;
        case Phase::Closing:
            die(ev, kCloseAbnormal, kCauseNoAnswer);
            break;
        case Phase::Held:
        case Phase::Flush:
            die(ev, close_code_ ? close_code_ : kCloseAbnormal,
                http_output_ ? "the peer stopped reading the HTTP response" : close_reason_, kCauseNotReading);
            break;
        default: break;
    }
}

bool Conn::accept(const std::vector<std::pair<std::string, std::string>>& extra, std::vector<Event>& ev) {
    if (phase_ != Phase::Decide || !request().websocket) return false;
    output_.queue_raw(ws_handshake::upgrade_response(request(), extra), true);
    open(ev);
    return true;
}

bool Conn::respond(int status, const std::string& type, const std::string& body,
                   const std::vector<std::pair<std::string, std::string>>& extra, bool hold) {
    if (phase_ != Phase::Decide) return false;
    output_.queue_raw(ws_handshake::http_response(request(), status, type, body, extra, hold));
    close_code_ = 0;
    close_reason_ = "HTTP " + std::to_string(status);
    initiated_here_ = true;
    phase_ = hold ? Phase::Held : Phase::Flush;
    http_output_ = true;
    deadline_ms_ = monotonic_ms() + (uint64_t)opt_.write_timeout_ms;
    return true;
}

bool Conn::send_message(SharedBytes msg, bool binary, const std::shared_ptr<SendReceipt>& receipt) {
    return can_send() && output_.send_message(std::move(msg), binary, receipt);
}

bool Conn::send_prefixed(Bytes prefix, SharedBytes body, size_t off, size_t len) {
    return can_send() && output_.send_prefixed(std::move(prefix), std::move(body), off, len);
}

bool Conn::send_control(uint8_t op, const std::string& payload, bool priority) {
    if (phase_ != Phase::Open && !(op == 0x8 && phase_ == Phase::Closing)) return false;
    return output_.send_control(op, payload, priority);
}

void Conn::close(uint16_t code, const std::string& reason, bool priority, std::vector<Event>& ev,
                 const SharedBytes& bye) {
    switch (phase_) {
        case Phase::Open: {
            std::string p;
            p.push_back(char(code >> 8));
            p.push_back(char(code & 0xff));
            // RFC 6455 sections 5.5 and 5.5.1 allow 125 bytes for the code and UTF-8 reason.
            size_t n = std::min(reason.size(), 125 - p.size());
            // A continuation byte (10xxxxxx) at the cut belongs to the preceding character.
            while (n > 0 && n < reason.size() && (reason[n] & 0xc0) == 0x80) --n;
            p.append(reason, 0, n);
            if (priority) output_.drop_unsent_data();
            // Reserve the two terminal frames even when data fills the send queue.
            if (bye) output_.queue_goodbye(bye);
            send_control(0x8, p, priority);
            close_sent_ = true;
            close_code_ = code;
            close_reason_ = reason;
            initiated_here_ = true;
            phase_ = Phase::Closing;
            // The close waits behind local output without an elapsed-time cutoff.
            deadline_ms_ = 0;
            break;
        }
        case Phase::Closing:
        case Phase::Flush:
        case Phase::Dead:
            break;
        default:   // not upgraded: just end it
            initiated_here_ = true;
            close_code_ = code;
            close_reason_ = reason;
            die(ev, code, reason);
            break;
    }
}

void Conn::shutdown(uint16_t code, int timeout_ms, std::vector<Event>& ev) {
    peer_close_timeout_ms_ = std::max(0, timeout_ms);
    if (phase_ == Phase::Held) phase_ = Phase::Flush;
    else if (phase_ != Phase::Closing && phase_ != Phase::Flush)
        close(code, "server shutting down", false, ev);
}

void Conn::abort(uint16_t code, const std::string& reason, const SharedBytes& bye, std::vector<Event>& ev) {
    close(code, reason, false, ev, bye);
    // HTTP has no BYE. Give its final response the same nonblocking
    // write opportunity as a WebSocket close.
    if (phase_ == Phase::Flush && http_output_) flush(ev);
    if (dead()) return;
    if (phase_ == Phase::Closing && output_.prepare_abort()) flush(ev);
    if (close_written_) die(ev, close_code_, close_reason_, kCauseNotAwaited);
    else die(ev, kCloseAbnormal, kCauseAborted);
}

void Conn::flush(std::vector<Event>& ev) {
    if (phase_ == Phase::Dead || phase_ == Phase::Connecting) return;
    const bool had = !output_.empty();
    while (!output_.empty()) {
        for (;;) {
            const auto [p, n] = output_.next_bytes();
            if (!n) break;
            const long long w = sock_send(fd_, p, n);
            if (w < 0) {
                const int e = socket_error();
                if (would_block(e)) {
                    // Bound a peer that stops reading, not time spent in the local queue.
                    if (!http_output_ && !stalled_write_deadline_ms_)
                        stalled_write_deadline_ms_ = monotonic_ms() + (uint64_t)opt_.write_timeout_ms;
                    return;
                }
                if (interrupted(e)) return;
                // The peer reset the connection, but what it sent before its end
                // can still wait in the socket: read it first, at most one poll's
                // read budget, so that its last message (an action's reply just
                // before its process exits) arrives before Closed and is not lost
                // to a write that came first. Any other error (ENOBUFS, ENOMEM)
                // ends the connection at once. Windows is not covered: Winsock can
                // drop the unread data at the reset, so this read can find nothing
                // there, and only the peer's own close, which writes its last
                // messages before its close frame, keeps them (untested there).
                const std::string why = "send: " + sock_error_text(e);
                if (!reading_ && peer_reset(e) && (phase_ == Phase::Open || phase_ == Phase::Closing))
                    read_some(ev);
                die(ev, close_code_ ? close_code_ : kCloseAbnormal, why, sock_error_text(e));
                return;
            }
            output_.consume((size_t)w);
            if (w > 0) stalled_write_deadline_ms_ = 0;
            if (w > 0 && http_output_)
                deadline_ms_ = monotonic_ms() + (uint64_t)opt_.write_timeout_ms;
        }
        if (output_.finish_frame()) {
            close_written_ = true;
            if (phase_ == Phase::Closing)
                deadline_ms_ = monotonic_ms() + (uint64_t)peer_close_timeout_ms_;
        }
        output_.pop_frame();
    }
    if (had && phase_ == Phase::Open) {
        Event e;
        e.type = Event::Type::Writable;
        e.conn = id_;
        ev.push_back(std::move(e));
    }
    if (phase_ == Phase::Flush) {
        ::shutdown(fd_, shutdown_write);
        die(ev, close_code_, close_reason_, kCauseNotAwaited);
    } else if (phase_ == Phase::Held) {
        deadline_ms_ = 0;   // The owner retains this HTTP connection after its reply.
    }
}

void Conn::die(std::vector<Event>& ev, uint16_t code, const std::string& reason, const std::string& cause) {
    if (phase_ == Phase::Dead) return;
    phase_ = Phase::Dead;
    drop_socket();
    if (!reported_) return;
    Event e;
    e.type = Event::Type::Closed;
    e.conn = id_;
    e.code = code;
    e.reason = reason;
    e.http_status = exchange_.status();
    e.initiated_here = initiated_here_;
    if (initiated_here_) e.requested = CloseStatus{close_code_, close_reason_};
    e.peer_close = close_received_ ? peer_close_ : CloseStatus{kCloseAbnormal, cause.empty() ? reason : cause};
    e.unsent_bytes = output_.unsent_bytes();
    if ((close_written_ || http_output_) && !e.unsent_bytes) e.delivery = Delivery::Sent;
    ev.push_back(std::move(e));
}

// A pending request and a last answer leave the input in the socket.
bool Conn::reads() const {
    return phase_ != Phase::Flush && (phase_ != Phase::Decide || watch_end_);
}

void Conn::drop_socket() {
    if (fd_ != invalid_socket) {
        close_socket(fd_);
        fd_ = invalid_socket;
    }
}

void Conn::read_some(std::vector<Event>& ev) {
    auto receipt = input_receipt_.lock();
    size_t budget = std::max<size_t>(1, opt_.read_budget_bytes);
    if (receipt && receipt->pending()) budget = std::min(budget, receipt->remaining_);
    else receipt.reset();
    reading_ = true;
    read_loop(ev, budget, receipt.get());
    reading_ = false;
}

void Conn::read_loop(std::vector<Event>& ev, size_t budget, InputReceipt* receipt) {
    uint8_t buf[kReadChunk];
    while (budget > 0 && phase_ != Phase::Dead && reads()) {
        const long long r = sock_recv(fd_, buf, std::min(sizeof buf, budget));
        if (r == 0) {
            if (receipt) receipt->remaining_ = 0;
            // The peer ended the TCP connection.
            if (close_received_ || close_sent_)
                die(ev, close_code_ ? close_code_ : kCloseNoStatus, close_reason_, kCauseNoCloseFrame);
            else
                die(ev, kCloseAbnormal, kCauseNoCloseFrame);
            return;
        }
        if (r < 0) {
            const int e = socket_error();
            if (interrupted(e)) continue;   // a signal came first: read again
            if (receipt) receipt->remaining_ = 0;
            if (would_block(e)) return;
            die(ev, kCloseAbnormal, "recv: " + sock_error_text(e), sock_error_text(e));
            return;
        }
        last_input_ms_ = monotonic_ms();
        const size_t received = static_cast<size_t>(r);
        budget -= received;
        if (receipt) receipt->remaining_ -= received;
        switch (phase_) {
            case Phase::ReadHead:
            case Phase::AwaitUpgrade:
                read_head(buf, (size_t)r, ev);
                break;
            case Phase::Held:
                die(ev, kCloseNormal, "the HTTP connection ended");
                return;
            case Phase::ReadBody:
                read_body(buf, (size_t)r, ev);
                break;
            case Phase::Open:
            case Phase::Closing:
                feed(buf, (size_t)r, ev);
                break;
            case Phase::Decide:
                // A connection carries one request (respond ends it, and Phase::Held ends at its
                // next byte), thus these bytes belong to no request.
                break;
            default:
                break;
        }
    }
}

void Conn::read_head(const uint8_t* p, size_t n, std::vector<Event>& ev) {
    std::string head;
    const auto state = exchange_.append_head(p, n, opt_, head);
    if (state == WsExchange::Head::Partial) return;
    if (state == WsExchange::Head::TooLarge) {
        if (role_ == Role::Server) server_bad_head(431, ev);
        else die(ev, kCloseAbnormal, "upgrade response head too large");
        return;
    }
    if (role_ == Role::Server) server_head(head, ev);
    else client_head(head, ev);
}

void Conn::server_bad_head(int status, std::vector<Event>& ev) {
    phase_ = Phase::Decide;
    exchange_.bad_request();
    respond(status, "text/plain; charset=utf-8", std::string(status_text(status)) + "\n", {});
    flush(ev);
}

void Conn::server_head(const std::string& head, std::vector<Event>& ev) {
    if (!exchange_.read_request(head, opt_)) {
        server_bad_head(400, ev);
        return;
    }
    if (exchange_.needs_body()) {
        phase_ = Phase::ReadBody;
        deadline_ms_ = monotonic_ms() + (uint64_t)opt_.body_timeout_ms;
        // Body bytes that arrived right behind the head.
        if (const auto b = exchange_.take_excess(); !b.empty()) {
            read_body(b.data(), b.size(), ev);
        }
        return;
    }
    report_request(ev);
}

void Conn::read_body(const uint8_t* p, size_t n, std::vector<Event>& ev) {
    const size_t take = exchange_.append_body(p, n);
    if (take > 0) deadline_ms_ = monotonic_ms() + (uint64_t)opt_.body_timeout_ms;
    if (exchange_.needs_body()) return;
    // Bytes beyond the body are dropped: one request per connection.
    report_request(ev);
}

void Conn::report_request(std::vector<Event>& ev) {
    phase_ = Phase::Decide;
    deadline_ms_ = 0;
    reported_ = true;
    Event e;
    e.type = Event::Type::Request;
    e.conn = id_;
    e.request = exchange_.take_request();
    ev.push_back(std::move(e));
}

void Conn::client_head(const std::string& head, std::vector<Event>& ev) {
    const auto error = exchange_.check_response(head);
    if (!error.empty()) {
        die(ev, kCloseAbnormal, error);
        return;
    }
    open(ev);
}

void Conn::open(std::vector<Event>& ev) {
    phase_ = Phase::Open;
    deadline_ms_ = 0;
    reported_ = true;
    Event e;
    e.type = Event::Type::Open;
    e.conn = id_;
    ev.push_back(std::move(e));
    if (const auto b = exchange_.take_excess(); !b.empty()) {
        feed(b.data(), b.size(), ev);
    }
}

void Conn::fail(uint16_t code, const std::string& why, std::vector<Event>& ev) {
    if (phase_ == Phase::Open) {
        close(code, why, /*priority=*/true, ev);
    }
    phase_ = Phase::Flush;   // write the close, then end the TCP connection
    deadline_ms_ = monotonic_ms() + (uint64_t)opt_.close_timeout_ms;
}

void Conn::feed(const uint8_t* p, size_t n, std::vector<Event>& ev) {
    while (n > 0 && (phase_ == Phase::Open || phase_ == Phase::Closing)) {
        auto result = reader_.read(p, n, phase_ == Phase::Open);
        if (result.error) {
            fail(result.error, result.reason, ev);
            return;
        }
        if (result.op >= 0x8) {
            on_control(result.op, result.payload, ev);
        } else if (result.op) {
            Event e;
            e.type = Event::Type::Message;
            e.conn = id_;
            e.binary = result.op == 2;
            e.data.swap(result.payload);
            ev.push_back(std::move(e));
        }
    }
}

void Conn::on_control(uint8_t op, const Bytes& payload, std::vector<Event>& ev) {
    if (op == 0x9) {   // ping: pong with the same payload, ahead of queued data
        if (phase_ != Phase::Open) return;
        // At most one pong waits unsent: a newer ping's replaces it (RFC 6455
        // 5.5.3). It counts against max_queued_bytes; past it the connection
        // closes with 1008, as the hub closes a full send queue.
        output_.drop_unsent_pong();
        if (output_.queued_bytes() + payload.size() + 14 > opt_.max_queued_bytes) {
            fail(kClosePolicy, "send queue full", ev);
            return;
        }
        send_control(0xA, std::string(payload.begin(), payload.end()), true);
        return;
    }
    if (op == 0xA) {   // pong: reported, so a sender can measure the round trip
        Event e;
        e.type = Event::Type::Pong;
        e.conn = id_;
        e.data = payload;
        ev.push_back(std::move(e));
        return;
    }
    // close
    uint16_t code = kCloseNoStatus;
    std::string reason;
    if (payload.size() == 1) { fail(kCloseProtocolError, "a close frame of one byte", ev); return; }
    if (payload.size() >= 2) {
        code = uint16_t((payload[0] << 8) | payload[1]);
        reason.assign(payload.begin() + 2, payload.end());
        if (!ws_frame::valid_close_code(code)) { fail(kCloseProtocolError, "invalid close code " + std::to_string(code), ev); return; }
    }
    close_received_ = true;
    peer_close_ = CloseStatus{code, reason};
    if (!close_sent_) {
        // The peer started: echo its code, then end the connection.
        std::string p;
        if (code != kCloseNoStatus) {
            p.push_back(char(code >> 8));
            p.push_back(char(code & 0xff));
        }
        output_.drop_unsent_data();
        send_control(0x8, p, true);
        close_sent_ = true;
        close_code_ = code;
        close_reason_ = reason;
        initiated_here_ = false;
    }
    // The peer close arrived: finish local output and the reply, then end TCP.
    phase_ = Phase::Flush;
    // The peer answered. The remaining local output uses only the blocked-write timer.
    deadline_ms_ = 0;
    flush(ev);
}

void tune_socket(sock_t fd) {
    int on = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char*)&on, sizeof on);
    suppress_sigpipe(fd);
}

// One poll(2) round over a waker and the given connections (plus a listener).
// Returns the revents per entry in the same order.
std::vector<short> wait_round(Waker* waker, intptr_t listen_fd, bool listen_ready,
                              const std::vector<Conn*>& conns, int timeout_ms) {
    SocketPoll poll(waker, listen_fd, listen_ready, conns.size());
    for (Conn* c : conns) poll.add(c->fd(), c->interest());
    return poll.wait(timeout_ms);
}

}  // namespace caliper_net
