// A write of a draw stays valid while the selection that it used is the same on the CPU and in the mask.
#include "runtime/interface_engine/ui_snapshot_filter.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

TEST_CASE("ui_piece: snapshot filter avoids legacy selection and string/duplicate mask false positives (F5)") {
    using namespace caliper_ui;

    auto make_int_pick = [](std::string space, std::vector<std::int64_t> keys, std::string panel = {}) {
        UiPickData pk;
        pk.space = std::move(space);
        if (!panel.empty()) pk.panel = std::move(panel);
        for (const std::int64_t k : keys) pk.keys.push_back(UiPickKey::from_int(k));
        if (!keys.empty()) {
            pk.key = UiPickKey::from_int(keys.front());
            pk.index = keys.front();
        }
        return pk;
    };

    SUBCASE("panel switching last_pick from managed space 'other' to 'items' does not conflict on 'other'") {
        UiFrameInput before;
        before.key_spaces["other"].selection = make_int_pick("other", {10}, "panel_b");
        before.key_spaces["other"].selection_seq = 1;
        before.key_spaces["items"].selection = make_int_pick("items", {1}, "panel_a");
        before.key_spaces["items"].selection_seq = 1;
        before.selections = {
            {"panel_b", {{"space", "other"}, {"key", 10}}},
            {"panel_a", {{"space", "items"}, {"key", 1}}},
        };

        UiFrameInput now = before;
        // Panel B now selects in "items"; "other" stays unchanged in key_spaces.
        now.key_spaces["items"].selection = make_int_pick("items", {20}, "panel_b");
        now.key_spaces["items"].selection_seq = 2;
        now.selections["panel_b"] = {{"space", "items"}, {"key", 20}};

        CHECK_FALSE(selection_space_changed(
            before.key_spaces, before.selections, now.key_spaces, now.selections, "other"));
        CHECK(selection_space_changed(
            before.key_spaces, before.selections, now.key_spaces, now.selections, "items"));

        // An uncontested pick write on "other" survives filter_published_outputs.
        UiPickWrite pw;
        pw.space = "other";
        pw.fields = {{"key", 2}};
        std::vector<UiStateWrite> state_writes{{"derived_other", 42}};
        std::vector<UiPickWrite> pick_writes{pw};
        std::optional<UiPickWrite> pick_write = pw;
        std::vector<UiCursorWrite> cursor_writes;
        std::vector<UiCommandCall> commands;
        std::size_t commands_queued = 0;

        const auto res = filter_published_outputs(
            make_dispatch_snapshot(before),
            make_dispatch_snapshot(now),
            {}, {}, {"other"}, nullptr,
            state_writes, pick_writes, pick_write, cursor_writes, commands, commands_queued);
        CHECK_FALSE(res.dropped_effects);
        CHECK_FALSE(res.dropped_picks);
        CHECK_FALSE(res.key_space_conflict);
        CHECK(pick_writes.size() == 1);
        CHECK(state_writes.size() == 1);
        CHECK(res.skipped_mask_spaces.count("items") == 1);
        CHECK(res.skipped_mask_spaces.count("other") == 0);
    }

    SUBCASE("string-key CPU selection with hover-only GPU mask produces no false conflict") {
        UiFrameInput before;
        UiPickData str_pick;
        str_pick.space = "items";
        str_pick.key = UiPickKey::from_string("alpha");
        str_pick.keys = {*str_pick.key};
        before.key_spaces["items"].selection = str_pick;
        before.key_spaces["items"].selection_seq = 1;

        UiFrameInput now = before;
        auto hover_mask = std::make_shared<caliper_pick::MaskSnapshot>();
        hover_mask->version = 1;
        hover_mask->count = 0;
        hover_mask->hovered = 3;
        hover_mask->capacity = 32;
        hover_mask->bits = {0u};
        now.key_spaces["items"].mask = hover_mask;

        CHECK_FALSE(selection_space_changed(
            before.key_spaces, before.selections, now.key_spaces, now.selections, "items"));
    }

    SUBCASE("string-key CPU selection detects non-empty GPU mask conflict and checks mixed int keys (R2-F3)") {
        // String-only CPU selection conflicts with a later non-empty GPU region selection.
        {
            UiFrameInput before;
            UiPickData str_pick;
            str_pick.space = "items";
            str_pick.key = UiPickKey::from_string("alpha");
            str_pick.keys = {*str_pick.key};
            before.key_spaces["items"].selection = str_pick;
            before.key_spaces["items"].selection_seq = 1;

            UiFrameInput now = before;
            auto gpu_mask = std::make_shared<caliper_pick::MaskSnapshot>();
            gpu_mask->version = 1;
            gpu_mask->count = 1;
            gpu_mask->capacity = 32;
            gpu_mask->bits = {1u << 4};
            now.key_spaces["items"].mask = gpu_mask;

            CHECK(selection_space_changed(
                before.key_spaces, before.selections, now.key_spaces, now.selections, "items"));
        }

        // Mixed string + integer CPU selection matches mirrored integer keys and rejects mismatches.
        {
            UiFrameInput before;
            UiPickData mixed;
            mixed.space = "items";
            mixed.key = UiPickKey::from_string("alpha");
            mixed.keys = {
                UiPickKey::from_string("alpha"),
                UiPickKey::from_int(2),
                UiPickKey::from_int(5),
                UiPickKey::from_int(-1),
            };
            before.key_spaces["items"].selection = mixed;
            before.key_spaces["items"].selection_seq = 1;

            UiFrameInput now_match = before;
            auto mask_match = std::make_shared<caliper_pick::MaskSnapshot>();
            mask_match->version = 1;
            mask_match->count = 2;
            mask_match->capacity = 32;
            mask_match->bits = {(1u << 2) | (1u << 5)};
            now_match.key_spaces["items"].mask = mask_match;
            CHECK_FALSE(selection_space_changed(
                before.key_spaces, before.selections, now_match.key_spaces, now_match.selections, "items"));

            UiFrameInput now_mismatch = before;
            auto mask_mismatch = std::make_shared<caliper_pick::MaskSnapshot>();
            mask_mismatch->version = 1;
            mask_mismatch->count = 2;
            mask_mismatch->capacity = 32;
            mask_mismatch->bits = {(1u << 2) | (1u << 6)};
            now_mismatch.key_spaces["items"].mask = mask_mismatch;
            CHECK(selection_space_changed(
                before.key_spaces, before.selections, now_mismatch.key_spaces, now_mismatch.selections, "items"));

            UiFrameInput now_count = before;
            auto mask_count = std::make_shared<caliper_pick::MaskSnapshot>();
            mask_count->version = 1;
            mask_count->count = 1;
            mask_count->capacity = 32;
            mask_count->bits = {1u << 2};
            now_count.key_spaces["items"].mask = mask_count;
            CHECK(selection_space_changed(
                before.key_spaces, before.selections, now_count.key_spaces, now_count.selections, "items"));
        }
    }

    SUBCASE("duplicate integer keys in CPU selection match deduplicated GPU mask count") {
        UiFrameInput before;
        before.key_spaces["items"].selection = make_int_pick("items", {2, 2, 5, 2});
        before.key_spaces["items"].selection_seq = 1;

        UiFrameInput now = before;
        auto mask = std::make_shared<caliper_pick::MaskSnapshot>();
        mask->version = 1;
        mask->count = 2;
        mask->capacity = 32;
        mask->bits = {(1u << 2) | (1u << 5)};
        now.key_spaces["items"].mask = mask;

        CHECK_FALSE(selection_space_changed(
            before.key_spaces, before.selections, now.key_spaces, now.selections, "items"));
    }
}
