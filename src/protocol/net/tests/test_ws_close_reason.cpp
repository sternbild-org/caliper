// One thread drives both loopback peers. The client checks the close frame
// from the server, because the local close request keeps the full reason.
#include "protocol/net/ws.h"
#include "protocol/net/ws_client.h"
#include "protocol/net/ws_server.h"

#include <doctest/doctest.h>

#include <string>

using namespace caliper_net;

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
