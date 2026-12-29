// The WebSocket server owns the listener, its connections and their poll loop.
// One thread calls each function. Another thread can call wake() and abort_shutdown(). A listen error returns to the
// caller, and the end of a connection arrives as an event of poll(). The common values, the options and the events are
// in ws.h.
#pragma once

#include "protocol/net/ws.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace caliper_net {

class Conn;   // ws_connection.h
class Waker;  // ws_poll.h

// The server side: listens, accepts many connections, answers HTTP requests,
// upgrades to WebSocket, and keeps a send queue per connection.
class Server {
public:
    explicit Server(Options opt = Options());
    ~Server();   // closes every connection at once (no close handshake) and the listener
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // Binds `host` (numeric IPv4; default loopback) on `port` (0: an ephemeral
    // port, see port()) and listens. False with *err.
    bool listen(uint16_t port, std::string* err, const std::string& host = "127.0.0.1");
    uint16_t port() const { return port_; }
    bool listening() const;

    // Waits up to timeout_ms (0: do not wait, <0: until something happens) for
    // activity or wake(), handles it, and returns the events, in order.
    std::vector<Event> poll(int timeout_ms);
    // Thread-safe: makes a waiting poll() return.
    void wake();

    // Answers a pending Request.
    // accept: sends 101 Switching Protocols (the request must be a valid upgrade;
    //   extra_headers are added to the response). Event::Open follows.
    bool accept(ConnId c, const std::vector<std::pair<std::string, std::string>>& extra_headers = {});
    // respond: a plain HTTP response with this body (no body for HEAD), then
    //   the connection closes once it is written.
    bool respond(ConnId c, int status, const std::string& content_type, const std::string& body,
                 const std::vector<std::pair<std::string, std::string>>& extra_headers = {}, bool hold = false);
    // reject: respond(status) with a short text body ("403 Forbidden").
    bool reject(ConnId c, int status);
    // watch_end: from now on, the end of the client's stream closes the connection of
    //   this pending Request. Without it the server does not see a client that closes
    //   while its request waits, because the end of a stream is no hang-up. A client
    //   that ends only its sending side loses the answer. The server drops the bytes that
    //   arrive during the wait.
    void watch_end(ConnId c);

    // Queues one data message (binary unless `binary` is false). False when the
    // connection is not open (or closing) or the queue limit would be passed.
    bool send(ConnId c, SharedBytes msg, bool binary = true);
    bool send(ConnId c, SharedBytes msg, const std::shared_ptr<SendReceipt>& receipt);
    bool send(ConnId c, const void* data, size_t n, bool binary = true);
    // Queues one binary message made of `prefix` followed by body[offset,
    // offset + length), without copying the body: a forwarder sends a frame
    // with its own head in front of a payload shared by many connections.
    // With send_fragment_bytes set, the message is joined into one buffer and
    // sent as above.
    bool send(ConnId c, Bytes prefix, SharedBytes body, size_t offset, size_t length);
    bool ping(ConnId c, const std::string& payload = {});
    // Queues the close frame after local output (an upgraded connection), or
    // ends the HTTP exchange. The peer close timeout starts after the close
    // frame leaves the queue. Blocked writes use write_timeout_ms.
    // Event::Closed follows the reply, a peer timeout or EOF.
    void close(ConnId c, uint16_t code = kCloseNormal, const std::string& reason = {}, SharedBytes bye = {});
    // Discard unstarted output and attempt the final frames without a wait.
    void abort(ConnId c, uint16_t code, const std::string& reason, SharedBytes bye = {});
    // Thread-safe. Interrupt a current or subsequent shutdown drain.
    void abort_shutdown();

    // Back-pressure: bytes still to be written (0 when the id is unknown).
    size_t queued_bytes(ConnId c) const;
    size_t queued_messages(ConnId c) const;
    // The next polls read this prefix within the normal per-socket budget.
    std::shared_ptr<const InputReceipt> snapshot_input(ConnId c);
    bool is_open(ConnId c) const;   // upgraded, not closing
    size_t connections() const { return conns_.size(); }
    std::vector<ConnId> connection_ids() const;
    const HttpRequest* request(ConnId c) const;   // the request head of a connection

    // Stops listening and drains queued output before each WebSocket close.
    // timeout_ms bounds only the peer close after local output drains.
    // Polls until every connection ends and returns the final events.
    std::vector<Event> shutdown(uint16_t code = kCloseGoingAway, int timeout_ms = 10000);

private:
    Conn* find(ConnId c) const;
    Options opt_;
    intptr_t listen_fd_ = -1;
    uint16_t port_ = 0;
    std::unique_ptr<Waker> waker_;
    std::map<ConnId, std::unique_ptr<Conn>> conns_;
    ConnId next_id_ = 1;
    std::atomic<bool> abort_shutdown_{false};
    std::vector<Event> pending_;   // events of calls between polls, reported by the next poll
};

}  // namespace caliper_net
