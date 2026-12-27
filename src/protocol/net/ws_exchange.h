// An HTTP exchange holds the request, the upgrade key and any bytes after the head.
#pragma once

#include "protocol/net/ws_handshake.h"

namespace caliper_net {

class WsExchange {
public:
    enum class Head { Partial, TooLarge, Complete };

    const HttpRequest& request() const { return req_; }
    int status() const { return http_status_; }

    std::string start(const WsUrl& url, const std::string& origin, const ws_handshake::Headers& extra);

    Head append_head(const uint8_t* p, size_t n, const Options& opt, std::string& head);

    Bytes take_excess();

    void bad_request() { req_.method = "GET"; }

    bool read_request(const std::string& head, const Options& opt);

    bool needs_body() const { return body_.size() < body_need_; }

    size_t append_body(const uint8_t* p, size_t n);

    HttpRequest take_request();

    std::string check_response(const std::string& head);

private:
    std::string head_;
    Bytes leftover_;
    HttpRequest req_;           // without the body, which goes to the event
    std::string body_;          // ReadBody: the body so far
    size_t body_need_ = 0;      // ReadBody: its Content-Length
    std::string key_;
    int http_status_ = 0;
};

}  // namespace caliper_net
