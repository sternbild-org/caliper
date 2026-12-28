// A query without a path keeps its escapes until the request reads the parameter.
#include "protocol/net/ws_url.h"

#include "protocol/net/ws.h"

#include <doctest/doctest.h>

TEST_CASE("a WebSocket URL with only a query keeps an escaped ampersand in the parameter") {
    caliper_net::WsUrl url;
    std::string error;
    REQUIRE(caliper_net::parse_ws_url("ws://localhost?label=a%26b+c%2Bd#view", &url, &error));
    CHECK(url.target == "/?label=a%26b+c%2Bd");

    caliper_net::HttpRequest request;
    request.query = url.query;
    std::string label;
    REQUIRE(request.query_param("label", &label));
    CHECK(label == "a&b c+d");
}
