// Check source retention and guard results across private draw attempts.
#include "runtime/interface_engine/ui_piece_frame.h"

#include "runtime/interface_engine/ui_render_owner.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <string_view>

TEST_CASE("a private piece frame retains each source once and releases the caller callback") {
    caliper_ui::UiPieceRenderOwner render(nullptr, 8);
    caliper_ui::UiFrameInput input;
    auto bytes = std::make_shared<std::uint8_t>(9);
    auto& raw = input.raw_sources["pixels"];
    raw.data = bytes.get();
    raw.byte_len = 1;
    raw.step = 4;
    raw.owner = bytes;
    int reads = 0;
    input.source_read = [&](std::string_view) { ++reads; };

    caliper_ui::UiPieceFrame frame;
    frame.start_sources(input, 4, nullptr, {});
    frame.set_input(input, {80, 40}, true);
    frame.prepare_script({}, frame.check_sources(), input);
    frame.script_input().source_read("pixels");
    frame.script_input().source_read("pixels");
    CHECK(reads == 2);
    CHECK(frame.check_sources().complete());
    auto retained = frame.retain_input();
    REQUIRE(retained);
    REQUIRE(retained->bound_sources.size() == 1);
    CHECK(retained->bound_sources.front().slot == "pixels");
    CHECK(retained->raw_sources.at("pixels").owner == bytes);
    CHECK_FALSE(retained->source_read);
    CHECK_FALSE(retained->source_resolver);
    CHECK(retained->width == 80);
    CHECK(input.width == 0);
}

TEST_CASE("a private piece frame reports the peak usage of each guard across attempts") {
    caliper_ui::UiPieceRenderOwner render(nullptr, 9);
    caliper_ui::UiPieceFrame frame;
    caliper_ui::UiFrameResult first;
    first.guard_usage["memory_bytes"].used = 12;
    frame.record_usage(first);
    caliper_ui::UiFrameResult next;
    next.guard_usage["memory_bytes"].used = 7;
    next.guard_usage["widgets"].used = 3;
    frame.record_usage(next);
    CHECK(next.guard_usage.at("memory_bytes").used == 12);
    CHECK(next.guard_usage.at("widgets").used == 3);
}
