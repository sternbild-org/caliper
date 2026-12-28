// A piece reads typed snapshots of tensors, tables and resources, and the shape of the data stays.
#include "runtime/interface_engine/ui_sources_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>

using caliper_ui::test::RecordingBackend;

TEST_CASE("sources.resource preserves field offsets after an absent field") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    local resource = sources.resource("points")
    if not resource then error("missing resource") end
    local row = resource.values[1]
    if row.missing ~= nil or row.xy[1] ~= row[1] or row.xy[2] ~= row[2] or row.id ~= 7 then
        error("unexpected packed row")
    end
end }
)luau"));
    caliper_ui::UiFrameInput input;
    auto& data = input.resources["points"];
    data.count = 1;
    data.fields = {"xy", "missing", "id"};
    data.field_components = {2, 0, 1};
    data.values.push_back({3, 5, 7});
    std::string read;
    input.source_read = [&](std::string_view name) { read = name; };
    caliper_ui::test::Backend backend;
    const auto result = vm.frame(input, backend);
    REQUIRE(result.ok());
    CHECK(read == "points");
    CHECK(result.resource_elements_max_used == 1);
}

TEST_CASE("ui_piece: sources.tensor, sources.table, and sources.resource expose typed snapshots") {
    const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local missing_t = sources.tensor("absent")
        if missing_t ~= nil then
            error("expected nil for absent tensor")
        end
        local t = sources.tensor("weights")
        if t == nil then
            error("expected weights tensor")
        end
        if #t.shape ~= 2 or t.shape[1] ~= 2 or t.shape[2] ~= 3 then
            error("unexpected tensor shape")
        end
        if t.dtype ~= "f32" or #t.values ~= 6 or t.values[1] ~= 1.5 or t.values[6] ~= 6.5 then
            error("unexpected tensor values")
        end
        if t.truncated ~= true then
            error("expected tensor truncated flag")
        end
        if t.generation ~= 42 then
            error("unexpected tensor generation")
        end

        local missing_tb = sources.table("absent")
        if missing_tb ~= nil then
            error("expected nil for absent table")
        end
        local tb = sources.table("metrics")
        if tb == nil then
            error("expected metrics table")
        end
        if #tb.columns ~= 4 or tb.columns[1] ~= "step" or tb.columns[3] ~= "tag" then
            error("unexpected table columns")
        end
        if #tb.rows ~= 2 or tb.total_rows ~= 10 or tb.truncated ~= true then
            error("unexpected table row counts")
        end
        if tb.rows[1][1] ~= 0 or tb.rows[1][2] ~= 1.25 or tb.rows[1][3] ~= "train" or tb.rows[1][4] ~= true then
            error("unexpected table row 1 values")
        end
        if tb.rows[2][1] ~= 1 or tb.rows[2][3] ~= "val" or tb.rows[2][4] ~= false then
            error("unexpected table row 2 values")
        end

        local missing_r = sources.resource("absent")
        if missing_r ~= nil then
            error("expected nil for absent resource")
        end
        local rf = sources.resource("features")
        if rf == nil then
            error("expected features resource")
        end
        if rf.step ~= 42 or rf.count ~= 2 or rf.stride ~= 8 or #rf.fields ~= 2 or rf.fields[2] ~= "score" then
            error("unexpected structured resource metadata")
        end
        if rf.values[1].id ~= 7 or rf.values[1].score ~= 0.9 or rf.values[2].id ~= 11 then
            error("unexpected structured resource values")
        end

        local rn = sources.resource("norms")
        if rn == nil then
            error("expected norms scalar resource")
        end
        if rn.step ~= 42 or rn.count ~= 3 or rn.stride ~= 4 or #rn.fields ~= 0 then
            error("unexpected scalar resource metadata")
        end
        if rn.values[1] ~= 0.25 or rn.values[2] ~= 0.5 or rn.values[3] ~= 0.75 or rn.truncated ~= true then
            error("unexpected scalar resource values")
        end

        ui.text("sources ok")
    end,
}
)luau";

    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);

    caliper_ui::UiFrameInput input;
    input.panel_id = "inspector";
    input.tensors["weights"] = caliper_ui::UiTensorData{
        {2, 3},
        "f32",
        {1.5, 2.5, 3.5, 4.5, 5.5, 6.5},
        true,
        42,
    };
    input.tables["metrics"] = caliper_ui::UiTableData{
        {"step", "loss", "tag", "ok"},
        nlohmann::json::array({
            nlohmann::json::array({0, 1.25, "train", true}),
            nlohmann::json::array({1, 0.75, "val", false}),
        }),
        10,
        true,
    };
    input.resources["features"] = caliper_ui::UiResourceData{
        42,
        2,
        8,
        0,
        0,
        {"id", "score"},
        nlohmann::json::array({
            nlohmann::json::object({{"id", 7}, {"score", 0.9}}),
            nlohmann::json::object({{"id", 11}, {"score", 0.4}}),
        }),
        false,
    };
    input.resources["norms"] = caliper_ui::UiResourceData{
        42,
        3,
        4,
        0,
        0,
        {},
        nlohmann::json::array({0.25, 0.5, 0.75}),
        true,
    };

    RecordingBackend backend;
    const caliper_ui::UiFrameResult res = vm.frame(input, backend);
    REQUIRE_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
    REQUIRE(backend.calls.size() == 1);
    CHECK(backend.calls[0].label == "sources ok");
}
