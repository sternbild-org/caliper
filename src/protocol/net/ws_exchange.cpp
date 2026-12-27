// An HTTP exchange holds the request, the upgrade key and any bytes after the head.
#include "protocol/net/ws_exchange.h"

#include <algorithm>

namespace caliper_net {

std::string WsExchange::start(const WsUrl& url, const std::string& origin, const ws_handshake::Headers& extra) {
    key_ = ws_handshake::client_key();
    return ws_handshake::upgrade_request(url, origin, extra, key_);
}

WsExchange::Head WsExchange::append_head(const uint8_t* p, size_t n, const Options& opt, std::string& head) {
    const size_t before = head_.size();
    head_.append((const char*)p, n);
    const size_t from = before >= 3 ? before - 3 : 0;
    const size_t end = head_.find("\r\n\r\n", from);
    if (end == std::string::npos)
        return head_.size() > opt.max_header_bytes ? Head::TooLarge : Head::Partial;
    if (end + 4 > opt.max_header_bytes) return Head::TooLarge;
    head = head_.substr(0, end);
    leftover_.assign(head_.begin() + (std::ptrdiff_t)(end + 4), head_.end());
    head_.clear();
    head_.shrink_to_fit();
    return Head::Complete;
}

Bytes WsExchange::take_excess() {
    Bytes bytes;
    bytes.swap(leftover_);
    return bytes;
}

bool WsExchange::read_request(const std::string& head, const Options& opt) {
    HttpRequest r;
    if (!ws_handshake::parse_request(head, r)) return false;
    req_ = r;
    if (const size_t n = ws_handshake::body_size(req_, opt)) {
        body_need_ = n;
        body_.clear();
        body_.reserve(body_need_);
    }
    return true;
}

size_t WsExchange::append_body(const uint8_t* p, size_t n) {
    const size_t take = std::min(n, body_need_ - body_.size());
    body_.append((const char*)p, take);
    return take;
}

HttpRequest WsExchange::take_request() {
    HttpRequest request = req_;
    request.body = std::move(body_);
    body_.clear();
    body_.shrink_to_fit();
    return request;
}

std::string WsExchange::check_response(const std::string& head) {
    const auto result = ws_handshake::check_response(head, key_);
    if (!result.error.empty()) http_status_ = result.refusal_status;
    return result.error;
}

}  // namespace caliper_net
