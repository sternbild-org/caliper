// A split delimiter separates the HTTP head from the next protocol bytes.
#include "protocol/net/ws_exchange.h"

#include <doctest/doctest.h>

TEST_CASE("the HTTP exchange gives the excess bytes to the caller once") {
    using namespace caliper_net;
    WsExchange exchange;
    Options options;
    std::string head;
    auto append = [&](const std::string& chunk) {
        return exchange.append_head(reinterpret_cast<const uint8_t*>(chunk.data()), chunk.size(), options, head);
    };
    REQUIRE(append("GET /feed HTTP/1.1\r\n\r") == WsExchange::Head::Partial);
    REQUIRE(append("\nnext") == WsExchange::Head::Complete);
    REQUIRE(exchange.read_request(head, options));
    CHECK(exchange.request().target == "/feed");
    CHECK(exchange.take_excess() == Bytes({'n', 'e', 'x', 't'}));
    CHECK(exchange.take_excess().empty());
}
