// Both panel schedules run this case on a headless surface. The display thread supplies a new sample
// and an independent evaluation reply while the first stage holds its writes.
#include "runtime/interface_engine/platform/schedule.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_panel_host.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace {
using namespace caliper_ui;

// The resolver supplies an immutable lease or reuses the same borrowed storage on each display call.
enum class Sample { tensor, leased, borrowed };

void check_live_scan(UiPanelHost::Mode mode, Sample sample, bool source_leaves = false) {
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
    double storage = 0;
    auto sample_state = caliper::SourceState::ready;
    if (sample != Sample::tensor) input.source_resolver = [&](std::string_view slot, UiRawSource* out) {
        if (slot != "sample") return false;
        out->dtype = UiRawDType::f64;
        out->shape = {1};
        if (sample == Sample::leased) out->owner = std::make_shared<const double>(storage);
        out->data = static_cast<const std::uint8_t*>(out->owner ? out->owner.get() : &storage);
        out->byte_len = sizeof storage;
        return true;
    };
    const auto draw = [&](std::int64_t step) {
        input.cursor = {step, 30, step, /*live=*/true};
        input.step = step;
        input.source_revision = step;
        input.bound_sources = {{"live:sample", "sample", sample_state, step},
                               {"live:eval.reply", "reply", caliper::SourceState::ready, step, true}};
        // Distinct multiples identify the stored sample and the reply independently of the cursor.
        storage = double(step * 2);
        if (sample == Sample::tensor) input.tensors["sample"] = {{1}, "f32", {storage}};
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
    if (source_leaves) {
        // The first stage shows its mark over the idle frame. The source leaves before the scan is complete.
        auto out = draw(30);
        while (!(out.held_mark && out.held_stage.id == caliper::LoadStageId::scan)) out = draw(30);
        const auto previous = host.frames_drawn();
        sample_state = caliper::SourceState::unavailable;
        const auto check_cleared = [&] {
            out = draw(30);
            CHECK(out.source_gate.unavailable);
            CHECK(out.empty_state);
            CHECK_FALSE(out.kept_last_good_frame);
            CHECK_FALSE(out.shown_step.has_value());
            CHECK(out.state_writes.empty());
            CHECK(host.frames_drawn() == previous);
        };
        // A draw that started before the source left can end later. It must not reach the display either.
        do check_cleared();
        while (host.busy());
        check_cleared();
        // A draw in flight has a mark of its own. No mark stays after it ends.
        CHECK_FALSE(out.held_mark);
        // The source returns at a new step, and the scan starts again from its first stage.
        sample_state = caliper::SourceState::ready;
        do out = draw(50);
        while (out.frames == previous);
        nlohmann::json result;
        for (const auto& write : out.state_writes)
            if (write.id == "result") result = write.value;
        CHECK(result == "50/50/100 50/50/100 150");
        return;
    }
    // A second scan must start with fresh data after the first scan releases its inputs.
    scan(30, 40, "30/30/60 30/30/60 120");
    scan(50, 60, "50/50/100 50/50/100 180");
}
} // namespace

TEST_CASE("a live scan finishes with its first stored sample and the new evaluation reply") {
    using namespace caliper_ui;
    const auto check = [](UiPanelHost::Mode mode) {
        SUBCASE("tensor") { check_live_scan(mode, Sample::tensor); }
        SUBCASE("leased storage") { check_live_scan(mode, Sample::leased); }
        SUBCASE("borrowed storage") { check_live_scan(mode, Sample::borrowed); }
    };
    SUBCASE("live panel") { check(UiPanelHost::Mode::Live); }
    if (live_schedule == LiveSchedule::Worker) {
        SUBCASE("frame thread") { check(UiPanelHost::Mode::Synchronous); }
    }
}

TEST_CASE("a live scan clears its frame when a source leaves between two stages") {
    using namespace caliper_ui;
    const auto check = [](UiPanelHost::Mode mode) { check_live_scan(mode, Sample::tensor, true); };
    SUBCASE("live panel") { check(UiPanelHost::Mode::Live); }
    if (live_schedule == LiveSchedule::Worker) {
        SUBCASE("frame thread") { check(UiPanelHost::Mode::Synchronous); }
    }
}
