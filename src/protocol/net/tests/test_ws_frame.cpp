// Both forms of output use the same WebSocket length fields.
#include "protocol/net/ws_frame.h"

#include <doctest/doctest.h>

TEST_CASE("WebSocket frame headers use the short and extended lengths") {
    using namespace caliper_net;
    Bytes short_head, medium, large;
    ws_frame::append_header(short_head, 2, true, false, 125);
    ws_frame::append_header(medium, 2, true, true, 126);
    ws_frame::append_header(large, 2, true, false, 65536);
    CHECK(short_head == Bytes({0x82, 125}));
    CHECK(medium == Bytes({0x82, 0xfe, 0, 126}));
    CHECK(large == Bytes({0x82, 127, 0, 0, 0, 0, 0, 1, 0, 0}));
    CHECK(ws_frame::header_size(medium.data()) == medium.size() + 4);
    CHECK(ws_frame::decode_header(large.data()).length == 65536);
}
