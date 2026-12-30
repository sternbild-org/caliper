// A connection owns one socket and orders its WebSocket events on the caller thread.
// The endpoint owns the poll loop. A reported connection ends with one Closed event.
#pragma once

#include "caliper_net_sockets.h"
#include "protocol/net/ws.h"
#include "protocol/net/ws_exchange.h"
#include "protocol/net/ws_output.h"
#include "protocol/net/ws_reader.h"
#include "protocol/net/ws_url.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace caliper_net {

class Waker;

class Conn {
public:
    enum class Role { Server, Client };
    enum class Phase {
        Connecting,     // client: TCP connect in progress
        ReadHead,       // server: reading the request head
        ReadBody,       // server: reading a body that Options::body_limit allowed
        Held,           // HTTP reply sent; the owner tracks the lifetime of this socket
        Decide,         // server: Request reported, waiting for accept/respond/reject
        AwaitUpgrade,   // client: request sent, reading the response head
        Open,
        Closing,        // local output and close queued, then wait for the peer's
        Flush,          // write what is queued, then end the TCP connection
        Dead,
    };

    Conn(ConnId id, sockets::sock_t fd, Role role, const Options& opt);
    ~Conn();

    ConnId id() const { return id_; }
    sockets::sock_t fd() const { return fd_; }
    Role role() const { return role_; }
    Phase phase() const { return phase_; }
    void set_deadline(uint64_t t);
    uint64_t deadline() const;
    uint64_t last_input_ms() const { return last_input_ms_; }
    std::shared_ptr<const InputReceipt> snapshot_input();
    size_t queued_bytes() const { return output_.queued_bytes(); }
    size_t queued_messages() const { return output_.queued_messages(); }
    const HttpRequest& request() const { return exchange_.request(); }
    bool dead() const { return phase_ == Phase::Dead; }
    bool reported() const { return reported_; }   // a Request or Open went out

    // poll(2) interest.
    short interest() const;
    void watch_end();

    // A server waits for the request head. A client already knows its connection.
    void server_start();
    void client_start(bool connected, const WsUrl& u, const std::string& origin,
                      const std::vector<std::pair<std::string, std::string>>& extra);
    void on_poll(short revents, std::vector<Event>& ev);
    void on_timer(uint64_t now, std::vector<Event>& ev);
    bool accept(const std::vector<std::pair<std::string, std::string>>& extra, std::vector<Event>& ev);
    bool respond(int status, const std::string& type, const std::string& body,
                 const std::vector<std::pair<std::string, std::string>>& extra, bool hold = false);

    bool send_message(SharedBytes msg, bool binary, const std::shared_ptr<SendReceipt>& receipt = {});
    bool send_prefixed(Bytes prefix, SharedBytes body, size_t off, size_t len);
    bool send_control(uint8_t op, const std::string& payload, bool priority);

    // Starts the close handshake (an open connection) or ends the exchange.
    void close(uint16_t code, const std::string& reason, bool priority, std::vector<Event>& ev,
               const SharedBytes& bye = {});

    // A held HTTP reply must finish before the server drops the socket.
    void shutdown(uint16_t code, int timeout_ms, std::vector<Event>& ev);
    void abort(uint16_t code, const std::string& reason, const SharedBytes& bye, std::vector<Event>& ev);

    // Writes what the socket takes now. Reports Writable when the queue drains,
    // and ends the connection when a Flush finished.
    void flush(std::vector<Event>& ev);

private:
    // Ends the connection now and reports Closed (once, and only for a
    // connection the owner has heard of). The cause is the reason if it is empty.
    void die(std::vector<Event>& ev, uint16_t code, const std::string& reason, const std::string& cause = {});
    bool can_send() const { return phase_ == Phase::Open; }
    bool reads() const;
    void drop_socket();

    // Reads what the socket holds, at most Options::read_budget_bytes. A flush
    // that fails while a read runs (from a message's handler) does not read again.
    void read_some(std::vector<Event>& ev);
    void read_loop(std::vector<Event>& ev, size_t budget, InputReceipt* receipt);
    void read_head(const uint8_t* p, size_t n, std::vector<Event>& ev);

    // A request head the server cannot use: answer, then close quietly.
    void server_bad_head(int status, std::vector<Event>& ev);
    void server_head(const std::string& head, std::vector<Event>& ev);
    void read_body(const uint8_t* p, size_t n, std::vector<Event>& ev);

    // Reports the request (with its body, when one was read) and waits for
    // the owner's accept(), respond() or reject().
    void report_request(std::vector<Event>& ev);
    void client_head(const std::string& head, std::vector<Event>& ev);

    // Open must precede any frame that arrived with the HTTP head.
    void open(std::vector<Event>& ev);

    // A frame breaking RFC 6455: close with `code` at once and drop the rest.
    void fail(uint16_t code, const std::string& why, std::vector<Event>& ev);

    // The frame parser: header bytes, then the payload streamed into the
    // message (or control) buffer, unmasked on the way.
    void feed(const uint8_t* p, size_t n, std::vector<Event>& ev);
    void on_control(uint8_t op, const Bytes& payload, std::vector<Event>& ev);

    ConnId id_;
    sockets::sock_t fd_;
    Role role_;
    const Options& opt_;  // The endpoint owns these options until it destroys the connection.
    Phase phase_ = Phase::ReadHead;
    uint64_t deadline_ms_ = 0;
    uint64_t stalled_write_deadline_ms_ = 0;
    uint64_t last_input_ms_ = 0;
    bool reported_ = false;

    WsExchange exchange_;

    WsReader reader_;
    WsOutput output_;
    bool reading_ = false;   // inside read_some()
    std::weak_ptr<InputReceipt> input_receipt_;
    bool http_output_ = false;
    bool watch_end_ = false;   // Decide: ask poll(2) for the end of the peer's stream

    // Close record
    bool close_sent_ = false, close_received_ = false, initiated_here_ = false;
    bool close_written_ = false;
    int peer_close_timeout_ms_;
    uint16_t close_code_ = 0;
    std::string close_reason_;
    CloseStatus peer_close_;
};

// Each stream socket of an endpoint sends without delay and raises no SIGPIPE.
void tune_socket(sockets::sock_t fd);

// The first two results belong to the wake socket and the optional listener.
std::vector<short> wait_round(Waker* waker, intptr_t listen_fd, bool listen_ready,
                              const std::vector<Conn*>& conns, int timeout_ms);

}  // namespace caliper_net
