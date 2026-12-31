// One thread drives both peers on loopback. A refusal must leave the
// send queue unchanged, even when one message needs many frames.
#include "protocol/net/ws.h"
#include "protocol/net/ws_client.h"
#include "protocol/net/ws_server.h"

#include <doctest/doctest.h>

#include <memory>
#include <string>

using namespace caliper_net;

TEST_CASE("net/ws: the send queue limit includes every fragment header") {
    // RFC 6455 section 5.2 gives each one-byte server frame a two-byte header.
    // A 30-byte queue fits ten frames. Sixteen payload bytes leave room for
    // one maximum header (14 bytes), but the 16 headers need 32 bytes.
    Options options;
    options.send_fragment_bytes = 1;
    options.max_queued_bytes = 30;
    Server server(options);

    // At 126 bytes the length field grows by two bytes. Each client frame
    // also has a four-byte mask. Allow two full frames and a one-byte tail.
    Options masked;
    masked.send_fragment_bytes = 126;
    masked.max_queued_bytes = 2 * (126 + 8) + (1 + 6);
    Client client(masked);
    std::string error;
    REQUIRE_MESSAGE(server.listen(0, &error), error);
    REQUIRE_MESSAGE(client.connect("ws://127.0.0.1:" + std::to_string(server.port()) + "/", &error), error);

    // The client opens only after it receives the complete upgrade response.
    ConnId conn = 0;
    while (client.state() != Client::State::Open && client.state() != Client::State::Closed) {
        for (const auto& event : server.poll(0)) {
            REQUIRE(event.type != Event::Type::Closed);
            if (event.type == Event::Type::Request) {
                conn = event.conn;
                REQUIRE(server.accept(conn));
            }
        }
        client.poll(0);
    }
    REQUIRE(client.state() == Client::State::Open);
    REQUIRE(server.is_open(conn));
    REQUIRE(server.queued_bytes(conn) == 0);
    REQUIRE(server.queued_messages(conn) == 0);

    SUBCASE("the whole message exceeds the limit") {
        CHECK_FALSE(server.send(conn, std::make_shared<const Bytes>(16)));
        CHECK(server.queued_bytes(conn) == 0);
        CHECK(server.queued_messages(conn) == 0);
    }
    SUBCASE("the whole message fits exactly") {
        REQUIRE(server.send(conn, std::make_shared<const Bytes>(10)));
        CHECK(server.queued_bytes(conn) == options.max_queued_bytes);
        CHECK(server.queued_messages(conn) == 1);
    }
    SUBCASE("a prefix and body must fit beside a queued frame") {
        REQUIRE(server.send(conn, std::make_shared<const Bytes>(1)));
        // The first frame takes three bytes. Only nine more frames fit.
        CHECK_FALSE(server.send(conn, Bytes{0}, std::make_shared<const Bytes>(9), 0, 9));
        CHECK(server.queued_bytes(conn) == 3);
        CHECK(server.queued_messages(conn) == 1);
    }
    SUBCASE("the client pays for every mask and the shorter final header") {
        const size_t payload = 2 * masked.send_fragment_bytes + 1;
        CHECK_FALSE(client.send(std::make_shared<const Bytes>(payload + 1)));
        CHECK(client.queued_bytes() == 0);
        REQUIRE(client.send(std::make_shared<const Bytes>(payload)));
        CHECK(client.queued_bytes() == masked.max_queued_bytes);
    }
}
