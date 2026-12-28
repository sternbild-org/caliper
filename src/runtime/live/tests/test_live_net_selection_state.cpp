// Check selection versions and item axes across publications and session changes.
#include "runtime/live/live_net_selection_state.h"

#include "caliper/live_net.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <vector>

using caliper_live::LinkedSelection;
using caliper_live::NetSelectionState;
namespace wire = caliper_net::wire;

TEST_CASE("a full set of item spaces accepts a replacement and ignores a new space") {
    NetSelectionState state;
    wire::Selection message;
    for (uint64_t i = 0; i < CALIPER_NET_MAX_ITEM_SPACES; ++i) {
        message.space = std::to_string(i);
        state.publish(NetSelectionState::decode(message));
    }
    message.space = "extra";
    state.publish(NetSelectionState::decode(message));
    message.space = "0";
    message.view = "samples";
    message.items.push(uint64_t{7});
    state.publish(NetSelectionState::decode(message));

    std::vector<LinkedSelection> result;
    const auto version = state.copy_to(&result);
    REQUIRE(result.size() == CALIPER_NET_MAX_ITEM_SPACES);
    CHECK(version == CALIPER_NET_MAX_ITEM_SPACES + 1);
    CHECK(result.front().space == "0");
    CHECK(result.front().view == "samples");
    CHECK(result.front().items == std::vector<uint64_t>{7});
    CHECK(result.front().seq == version);
}

TEST_CASE("a session change clears the axes and advances the version only for stored selections") {
    NetSelectionState state;
    state.publish_axes({{"loss", "", "", "steps"}});
    REQUIRE(state.item_axes().size() == 1);
    wire::Selection message;
    message.space = "steps";
    state.publish(NetSelectionState::decode(message));
    std::vector<LinkedSelection> result;
    const auto version = state.copy_to(&result);
    REQUIRE(result.size() == 1);
    state.clear();
    CHECK(state.item_axes().empty());
    CHECK(state.copy_to(&result) == version + 1);
    CHECK(result.empty());
    state.clear();
    CHECK(state.copy_to(&result) == version + 1);
}
