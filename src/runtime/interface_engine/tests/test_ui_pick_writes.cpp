// The last mark in a hover run determines the change from the previous frame.
#include "runtime/interface_engine/ui_pick_writes.h"

#include "runtime/interface_engine/ui_backend.h"

#include <doctest/doctest.h>

TEST_CASE("a return to the first hover key restores its version and sequence") {
    using namespace caliper_ui;
    UiFrameInput input;
    input.panel_id = "plot";
    input.slot_to_source["points"] = "samples";
    UiPickData original;
    original.key = UiPickKey::from_int(7);
    original.space = "points";
    auto& space = input.key_spaces["samples"];
    space.hovered = original;
    space.hovered->index = 7;
    space.version = 4;
    space.hover_seq = 9;
    input.picks_next_seq = 9;
    input.picks_global_version = 6;

    UiPickWrites picks;
    picks.begin_frame(input);
    UiPickData other = original;
    other.key = UiPickKey::from_int(8);
    picks.ingest_mark_pick(&input, nullptr, {other, {}}, true);
    CHECK(picks.version() == 7);
    CHECK(picks.key_spaces().at("samples").hover_seq == 10);
    picks.ingest_mark_pick(&input, nullptr, {original, {}}, true);
    CHECK(picks.version() == 6);
    CHECK(picks.key_spaces().at("samples").version == 4);
    CHECK(picks.key_spaces().at("samples").hover_seq == 9);
    UiFrameResult out;
    picks.finish_frame(out);
    REQUIRE(out.hover_writes.size() == 1);
    REQUIRE(out.hover_writes.front().pick.has_value());
    CHECK(out.hover_writes.front().pick->key == original.key);
    CHECK(out.hover_writes.front().space == "samples");
}
