// The handshake retains the request fields and the response status.
#include "protocol/net/ws_handshake.h"

#include <doctest/doctest.h>

TEST_CASE("the HTTP upgrade codec preserves the target, host override and status") {
    using namespace caliper_net;
    const auto key = ws_handshake::client_key();
    WsUrl url;
    url.host = "localhost";
    url.target = "/events?view=full";
    const auto request = ws_handshake::upgrade_request(url, "", {{"Host", "example.test"}}, key);
    HttpRequest parsed;
    REQUIRE(ws_handshake::parse_request(request, parsed));
    CHECK(parsed.websocket);
    CHECK(parsed.host == "example.test");
    CHECK(parsed.path == "/events");
    CHECK(parsed.query == "view=full");
    const auto accepted = ws_handshake::upgrade_response(parsed, {});
    CHECK(ws_handshake::check_response(accepted, key).error.empty());
    const auto refused = ws_handshake::http_response(parsed, 403, "", "", {}, false);
    CHECK(ws_handshake::check_response(refused, key).refusal_status == 403);
}
