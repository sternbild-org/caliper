// The WebSocket client owns one connection to a server and its poll loop.
// One thread calls each function. Another thread can call wake(). A setup error returns to the caller of connect(), and
// each later end arrives as an event of poll(). The common values, the options and the events are in ws.h.
#pragma once

#include "protocol/net/ws.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace caliper_net {

class Conn;   // ws_connection.h
class Waker;  // ws_poll.h

// The client side: one connection to a ws:// URL.
class Client {
public:
    enum class State { Idle, Connecting, Handshake, Open, Closing, Closed };

    explicit Client(Options opt = Options());
    ~Client();   // drops the connection at once
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    // Starts a non-blocking connect to `url` (ws://host:port/path?query). The
    // upgrade request carries `origin` when it is not empty, and extra_headers
    // (a "Host" entry replaces the default "<host>:<port>"). False with *err for
    // a bad URL, a host this layer does not resolve, or a socket error;
    // otherwise poll() reports Open or Closed. connect_timeout_ms bounds the
    // complete opening exchange, including the TCP connect and HTTP upgrade.
    // As in poll(), a negative value leaves the exchange open until a
    // network event or destruction of the client.
    bool connect(const std::string& url, std::string* err, const std::string& origin = {},
                 const std::vector<std::pair<std::string, std::string>>& extra_headers = {},
                 int connect_timeout_ms = 10000);
    State state() const;

    std::vector<Event> poll(int timeout_ms);
    void wake();   // thread-safe

    bool send(const void* data, size_t n, bool binary = true);
    bool send(SharedBytes msg, bool binary = true);
    bool send(SharedBytes msg, const std::shared_ptr<SendReceipt>& receipt);
    bool ping(const std::string& payload = {});
    void close(uint16_t code = kCloseNormal, const std::string& reason = {}, SharedBytes bye = {});
    void abort(uint16_t code, const std::string& reason, SharedBytes bye = {});
    size_t queued_bytes() const;
    uint64_t last_input_ms() const;
    std::shared_ptr<const InputReceipt> snapshot_input();

private:
    Options opt_;
    std::unique_ptr<Waker> waker_;
    std::unique_ptr<Conn> conn_;
    std::vector<Event> pending_;
};

}  // namespace caliper_net
