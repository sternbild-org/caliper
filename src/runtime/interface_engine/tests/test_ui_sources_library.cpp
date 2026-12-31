// The sources library exposes prepared data to a piece during its frame.
#include "runtime/interface_engine/ui_sources_library.h"

#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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

TEST_CASE("a piece reads one prepared tensor and draws a message for missing or incomplete scores") {
    struct Screen : caliper_ui::test::Backend {
        std::string message;
        void text(std::string_view text, bool, bool) override { message = text; }
    } screen;
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
--!strict
-- --8<-- [start:read-scores]
local function draw(_ctx: UiContext)
    local generation = sources.tensor_generation
    local scores = if generation and generation("scores") ~= nil then sources.tensor("scores") else nil
    if not scores or scores.truncated then
        ui.text("Scores unavailable or incomplete")
        return
    end
    ui.text(tostring(#scores.values))
end
-- --8<-- [end:read-scores]
return {draw = function(ctx: UiContext)
    local generation = assert(sources.tensor_generation)
    assert(sources.tensor_step("scores") == nil)
    assert(generation("scores") == nil or generation("scores") == 0)
    draw(ctx)
end}
)luau"));

    caliper_ui::UiFrameInput input;
    const auto limit = caliper_ui::limits::kTensorValuesMax;
    auto check = [&](std::size_t used, std::string_view message) {
        screen.message.clear();
        const auto result = vm.frame(input, screen);
        REQUIRE_MESSAGE(result.ok(), result.error.message);
        CHECK(result.tensor_values_max_used == used);
        CHECK(screen.message == message);
    };
    const auto unavailable = "Scores unavailable or incomplete";
    check(0, unavailable);

    // A live tensor above the maximum has only raw data and can have no step.
    std::vector<std::uint8_t> bytes(limit + 1);
    auto& raw = input.raw_sources["scores"];
    raw.dtype = caliper_ui::UiRawDType::u8;
    raw.shape = {static_cast<std::int64_t>(bytes.size())};
    raw.data = bytes.data();
    raw.byte_len = bytes.size();
    input.bound_sources.push_back({"scores", "scores", caliper::SourceState::ready, {}});
    check(0, unavailable);

    // Generation zero is valid. A prepared copy takes precedence over raw bytes.
    auto& scores = input.tensors["scores"];
    scores.dtype = "u8";
    scores.shape = {static_cast<std::int64_t>(limit)};
    scores.values.resize(limit);
    check(limit, std::to_string(limit));

    // The oversized fixture supplies complete rows up to the guard and marks the copy.
    scores.truncated = true;
    check(limit, unavailable);
}
