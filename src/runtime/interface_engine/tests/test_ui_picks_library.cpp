// A piece reads, changes and clears the picks of a key space, and its reads name what can cause a new draw.
#include "runtime/interface_engine/ui_picks_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string>

using caliper_ui::test::RecordingBackend;

TEST_CASE("picks.version falls back to the slot and records both key spaces") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    if picks.version("points") ~= 7 then error("unexpected version") end
end }
)luau"));
    caliper_ui::UiFrameInput input;
    input.slot_to_source["points"] = "mesh";
    input.key_spaces["points"].version = 7;
    caliper_ui::test::Backend backend;
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    CHECK(result.key_space_reads.count("points") == 1);
    CHECK(result.key_space_reads.count("mesh") == 1);
}

TEST_CASE("ui_piece: picks.selection, picks.hovered, and picks.select read, update, and clear picks") {
    caliper_ui::UiFrameInput base_input;
    base_input.panel_id = "inspector";
    base_input.selections = nlohmann::json::object({
        {"inspector", {{"entity", "inspector"}, {"index", 2}, {"value", 0.5}}},
        {"other_panel", {{"entity", "cloud"}, {"index", 9}, {"fields", {{"score", 0.8}}}}},
    });
    base_input.hovered = nlohmann::json::object({{"entity", "cloud"}, {"index", 4}, {"x", 1.25}, {"y", -0.5}});

    SUBCASE("reads current selection, named panel selection, hovered hit, and selects numeric index") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local cur = picks.selection()
        if cur == nil or cur.index ~= 2 or cur.value ~= 0.5 then
            error("unexpected current selection")
        end
        local other = picks.selection("other_panel")
        if other == nil or other.index ~= 9 or other.fields == nil or other.fields.score ~= 0.8 then
            error("unexpected other_panel selection")
        end
        local hov = picks.hovered()
        if hov == nil or hov.index ~= 4 or hov.x ~= 1.25 then
            error("unexpected hovered pick")
        end
        picks.select(3)
        local after = picks.selection()
        if after == nil or after.index ~= 3 then
            error("expected in-frame selection update")
        end
        ui.text("pick num ok")
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        const caliper_ui::UiFrameResult res = vm.frame(base_input, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        REQUIRE(res.pick_write.has_value());
        CHECK_FALSE(res.pick_write->clear);
        CHECK(res.pick_write->fields["index"] == 3);
        CHECK(res.pick_write->fields["value"].get<double>() == doctest::Approx(3.0));
    }

    SUBCASE("picks.select table target carries index, value, and custom fields") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        picks.select({ index = 5, value = 0.75, fields = { score = 0.75 } })
        ui.text("pick table ok")
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        const caliper_ui::UiFrameResult res = vm.frame(base_input, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        REQUIRE(res.pick_write.has_value());
        CHECK_FALSE(res.pick_write->clear);
        CHECK(res.pick_write->fields["index"] == 5);
        CHECK(res.pick_write->fields["value"].get<double>() == doctest::Approx(0.75));
        CHECK(res.pick_write->fields["fields"]["score"].get<double>() == doctest::Approx(0.75));
    }

    SUBCASE("picks.select(nil) clears selection") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        picks.select(nil)
        if picks.selection() ~= nil then
            error("expected selection to be cleared in-frame")
        end
        ui.text("pick clear ok")
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        const caliper_ui::UiFrameResult res = vm.frame(base_input, backend);
        REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
        REQUIRE(res.pick_write.has_value());
        CHECK(res.pick_write->clear);
    }
}
