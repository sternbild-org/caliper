// A control frame can separate two fragments of one message.
#include "protocol/net/ws_reader.h"

#include <doctest/doctest.h>

TEST_CASE("the reader delivers a ping between fragments before the complete message") {
    using namespace caliper_net;
    Options options;
    WsReader reader(false, options);
    const Bytes bytes{0x01, 1, 'a', 0x89, 0, 0x80, 1, 'b'};
    const auto* p = bytes.data();
    size_t n = bytes.size();
    auto next = [&] {
        WsReader::Result result;
        while (n && !result.op && !result.error) result = reader.read(p, n, true);
        return result;
    };
    const auto ping = next();
    REQUIRE(ping.op == 0x9);
    CHECK(ping.payload.empty());
    const auto message = next();
    REQUIRE(message.op == 1);
    CHECK(message.payload == Bytes({'a', 'b'}));
    CHECK(n == 0);
}
