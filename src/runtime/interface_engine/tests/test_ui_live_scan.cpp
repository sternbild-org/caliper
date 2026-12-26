// Both panel schedules run this case on a headless surface. The display thread supplies a new tensor
// and an independent evaluation reply while the first stage holds its writes.
#include "runtime/interface_engine/platform/schedule.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

namespace {
using namespace caliper_ui;

void check_live_scan(UiPanelHost::Mode mode) {
    HeadlessLandingUi surface;
    UiPanelHost host{mode};
    UiFrameLimits limits;
    // Defer collection of the first worker result until the next display input arrives.
    if (live_schedule == LiveSchedule::Worker) limits.quality_frame_ms = 0;
    host.set_piece("scan", "scan", R"luau(
return { draw = function(ctx: UiContext)
    if not state.get("active") then
        ui.text("Idle")
        return
    end
    local sample = sources.tensor("sample") :: TensorData
    local value = tostring(cursor.get().step) .. "/" .. tostring(ctx.step) .. "/" .. tostring(sample.values[1])
    local first = state.get("first") :: string?
    if not first then
        state.set("first", value)
        ui.scan_progress(1, 2)
        return
    end
    local reply = sources.tensor("reply") :: TensorData
    state.set("result", first .. " " .. value .. " " .. tostring(reply.values[1]))
    ui.text("Done")
end }
)luau", limits);
    UiFrameInput input;
    input.run = "run";
    input.panel_id = "scan";
    input.viewer_only = live_schedule == LiveSchedule::Sliced;
    input.can_evaluate = !input.viewer_only;
    const auto draw = [&](std::int64_t step) {
        input.cursor = {step, 30, step, /*live=*/true};
        input.step = step;
        input.source_revision = step;
        input.bound_sources = {{"live:sample", "sample", caliper::SourceState::ready, step},
                               {"live:eval.reply", "reply", caliper::SourceState::ready, step, true}};
        input.tensors["sample"] = {{1}, "f32", {double(step * 2)}};
        input.tensors["reply"] = {{1}, "f32", {double(step * 3)}};
        ++input.frame;
        UiPanelDrawOutput out;
        surface.frame([&] {
            ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
            ImGui::Begin("Panel");
            out = host.draw(ImGui::GetCursorScreenPos(), ImGui::GetWindowSize(), input, {});
            ImGui::End();
        });
        if (!out.error.ok()) FAIL(out.error.message);
        return out;
    };
    // Wait for a complete idle frame before the first scan, including asynchronous compilation.
    input.states["active"] = false;
    while (!draw(30).frames) {}
    input.states["active"] = true;
    const auto scan = [&](std::int64_t start, std::int64_t next, const std::string& expected) {
        const auto previous = host.frames_drawn();
        auto out = draw(start);
        bool saw_stage = false;
        while (out.frames == previous) {
            if (!out.state_writes.empty()) FAIL("The scan published its private writes.");
            if (out.held_mark && out.held_stage.id == caliper::LoadStageId::scan) {
                REQUIRE_FALSE(saw_stage);
                saw_stage = true;
            }
            out = draw(next);
        }
        CHECK(saw_stage);
        if (mode == UiPanelHost::Mode::Live) CHECK(out.published);
        nlohmann::json result;
        for (const auto& write : out.state_writes)
            if (write.id == "result") result = write.value;
        CHECK(result == expected);
        REQUIRE(out.shown_step.has_value());
        CHECK(*out.shown_step == start);
    };
    scan(30, 40, "30/30/60 30/30/60 120");
    scan(50, 60, "50/50/100 50/50/100 180");
}
} // namespace

TEST_CASE("a live scan finishes with its first stored tensor and the new evaluation reply") {
    using namespace caliper_ui;
    SUBCASE("live panel") { check_live_scan(UiPanelHost::Mode::Live); }
    if (live_schedule == LiveSchedule::Worker) {
        SUBCASE("frame thread") { check_live_scan(UiPanelHost::Mode::Synchronous); }
    }
}
