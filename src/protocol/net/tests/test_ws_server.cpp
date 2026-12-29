// An unknown connection cannot create a close event on the server.
#include "protocol/net/ws_server.h"

#include <doctest/doctest.h>

TEST_CASE("a WebSocket server ignores a close for an unknown connection") {
    using namespace caliper_net;
    Server server;
    server.close(1, kCloseGoingAway);
    CHECK(server.connections() == 0);
    CHECK(server.poll(0).empty());
    CHECK(server.shutdown().empty());
}
