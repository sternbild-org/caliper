// A client without a connection cannot issue a send receipt.
#include "protocol/net/ws_client.h"

#include <doctest/doctest.h>

#include <memory>

TEST_CASE("an idle WebSocket client refuses tracked output without a send receipt") {
    using namespace caliper_net;
    Client client;
    const auto receipt = std::make_shared<SendReceipt>();
    CHECK_FALSE(client.send(std::make_shared<Bytes>(Bytes{1}), receipt));
    CHECK(client.queued_bytes() == 0);
    CHECK_FALSE(receipt->sent_at.has_value());
    CHECK(client.poll(0).empty());
}
