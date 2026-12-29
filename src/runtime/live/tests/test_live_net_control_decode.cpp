// Check the values a frame receives from a controls message.
#include "runtime/live/live_net_control_decode.h"

#include "caliper/live_net.h"

#include <doctest/doctest.h>

TEST_CASE("an empty controls message has no run step") {
    const auto values = caliper_live::decode_control_values({});
    CHECK(values.run_state == CALIPER_NET_RUN_NONE);
    CHECK_FALSE(values.has_step);
    CHECK(values.params.empty());
    CHECK(values.actions.empty());
}

TEST_CASE("the frame receives the current and pending values in message order") {
    using caliper_net::Json;
    caliper_net::wire::Controls message;
    message.run.set("step", 0);
    message.params.push(Json::object_of({{"name", "size"}, {"value", 3}, {"pending", 4}}));
    message.params.push(Json::object_of({{"name", "scale"}, {"log", true}}));
    message.actions.push(Json::object_of({{"name", "save"}, {"queued", true}}));
    const auto values = caliper_live::decode_control_values(message);
    CHECK(values.has_step);
    CHECK(values.step == 0);
    REQUIRE(values.params.size() == 2);
    CHECK(values.params[0].name == "size");
    CHECK(values.params[0].value == Json(3));
    CHECK(values.params[0].pending == Json(4));
    CHECK(values.params[1].name == "scale");
    CHECK(values.params[1].log);
    REQUIRE(values.actions.size() == 1);
    CHECK(values.actions[0].queued);
}
