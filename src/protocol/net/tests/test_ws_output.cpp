// A receipt marks the last fragment, and a partial message prevents an abort frame.
#include "protocol/net/ws_output.h"

#include <doctest/doctest.h>

TEST_CASE("the output queue counts one message across fragments and completes its receipt at the end") {
    using namespace caliper_net;
    Options options;
    options.send_fragment_bytes = 2;
    WsOutput output(false, options);
    const auto receipt = std::make_shared<SendReceipt>();
    REQUIRE(output.send_message(std::make_shared<Bytes>(Bytes{1, 2, 3}), true, receipt));
    CHECK(output.queued_messages() == 1);
    CHECK(output.queued_bytes() == 7);
    auto write_frame = [&] {
        output.consume(output.next_bytes().second);
        output.consume(output.next_bytes().second);
        CHECK_FALSE(output.finish_frame());
        output.pop_frame();
    };
    write_frame();
    CHECK_FALSE(output.prepare_abort());
    CHECK_FALSE(receipt->sent_at.has_value());
    CHECK(output.queued_messages() == 1);
    write_frame();
    CHECK(receipt->sent_at.has_value());
    CHECK(output.empty());
    CHECK(output.queued_messages() == 0);
    CHECK(output.queued_bytes() == 0);
}
