// The loopback client checks the close frame because the local close request
// keeps the full reason.
#include "caliper/live_net.h"
#include "protocol/net/json.h"
#include "protocol/net/net_sender.h"
#include "protocol/net/wire.h"
#include "protocol/net/ws.h"
#include "protocol/net/ws_client.h"
#include "protocol/net/ws_server.h"
#include "../../../../tests/support/net_hub.h"

#include <doctest/doctest.h>

#include <string>

using namespace caliper_net;

namespace {

void check_hello_refusal(const std::string& url) {
    // The diagnostic and opening quote take 47 bytes. Place a four-byte character
    // across the old 120-byte cut, just inside the 123 bytes of RFC 6455 section 5.5.1.
    const std::string value = std::string(72, 'a') + "\xf0\x9f\x98\x80";
    Json hello = Json::object();
    hello.set("role", CALIPER_NET_ROLE_VIEWER);
    hello.set("capabilities", value);   // HELLO requires a list of strings.
    Bytes frame;
    REQUIRE(wire::encode_frame(CALIPER_NET_MSG_HELLO, hello, {}, &frame));

    Client client;
    std::string error;
    REQUIRE(client.connect(url, &error, {}, {}, -1));   // Wait for the upgrade without a deadline.
    for (;;) {
        for (const auto& event : client.poll(-1)) {
            if (event.type == Event::Type::Open) REQUIRE(client.send(frame.data(), frame.size()));
            if (event.type != Event::Type::Closed) continue;
            CHECK(event.peer_close.code == CALIPER_NET_CLOSE_PROTOCOL_ERROR);
            CHECK(event.peer_close.reason.size() == 123);
            CHECK(event.peer_close.reason.ends_with(value));
            return;
        }
    }
}

}  // namespace

TEST_CASE("net/ws: the hub sends a complete UTF-8 close reason for an invalid hello") {
    hub_test::HubRunner hub;
    check_hello_refusal(hub.url());
}

TEST_CASE("net/ws: the sender sends a complete UTF-8 close reason for an invalid hello") {
    const auto id = wire::Identity{"refusal", "sender.py"}.to_json().dump();
    // One viewer connects to the port that the system assigns.
    NetSender sender(0, hub_test::kToken, "", id, "{}", {}, 1, CALIPER_NET_SERIES_RETAIN_MIN,
                     CALIPER_NET_HANDSHAKE_TIMEOUT_MS, CALIPER_NET_PING_INTERVAL_MS, CALIPER_NET_IDLE_TIMEOUT_MS);
    check_hello_refusal("ws://127.0.0.1:" + std::to_string(sender.port()) + CALIPER_NET_PATH
                        "?" CALIPER_NET_TOKEN_PARAM "=" + hub_test::kToken);
}

TEST_CASE("net/ws: a close reason keeps the longest complete UTF-8 prefix") {
    const auto check = [](const std::string& prefix, const std::string& suffix) {
        Server server;
        Client client;
        std::string error;
        REQUIRE_MESSAGE(server.listen(0, &error), error);
        REQUIRE_MESSAGE(client.connect("ws://127.0.0.1:" + std::to_string(server.port()) + "/", &error), error);

        for (;;) {
            for (const auto& event : server.poll(0)) {
                if (event.type == Event::Type::Request) {
                    REQUIRE(server.accept(event.conn));
                    server.close(event.conn, kCloseNormal, prefix + suffix);
                }
            }
            for (const auto& event : client.poll(0)) {
                if (event.type != Event::Type::Closed) continue;
                CHECK(event.peer_close.code == kCloseNormal);
                CAPTURE(event.peer_close.reason.size());
                CHECK(event.peer_close.reason == prefix);
                return;
            }
        }
    };

    // RFC 6455 sections 5.5 and 5.5.1 leave 123 of 125 bytes after the code.
    constexpr size_t room = 123;
    for (const std::string character : {"\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80"}) {
        for (size_t cut = 1; cut < character.size(); ++cut)
            check(std::string(room - cut, 'a'), character);
        const std::string full = std::string(room - character.size(), 'a') + character;
        check(full, "");
        check(full, "x");
    }
}
