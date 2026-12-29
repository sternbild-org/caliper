// The browser schedule on a test clock: a due frame suspends the script, and the next display frame continues it.
#include "runtime/interface_engine/platform/schedule.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/ui/control_press.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

namespace caliper_ui {
namespace {
bool frame_due = false;
}

const LiveSchedule live_schedule = LiveSchedule::Sliced;
AnalysisLock::AnalysisLock() = default;
AnalysisLock::~AnalysisLock() = default;
bool fixed_clock_requested() { return true; }
double frame_tick_ms() { return 0; }
double elapsed_ms() { return frame_due ? limits::kQualityFrameMs : 0; }

namespace {
// A page that follows a live run, with one panel.
struct FollowedRun {
    HeadlessLandingUi surface;
    UiPanelHost host{UiPanelHost::Mode::Live};
    UiFrameInput input;

    FollowedRun() {
        host.set_piece("probe", "probe", R"luau(
return { draw = function(_ctx: UiContext)
    local step = cursor.get().step
    if ui.button("Step " .. tostring(step) .. "##press") then cursor.set(step) end
end }
)luau");
        input.viewer_only = true;
        input.run = "run";
    }

    UiPanelDrawOutput draw(std::int64_t step) {
        input.step = step;
        input.cursor = {step, 30, step, /*live=*/true};
        input.cursor.has_history = true;
        ++input.frame;
        UiPanelDrawOutput out;
        surface.frame([&] {
            ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
            ImGui::Begin("Page");
            out = host.draw(ImGui::GetCursorScreenPos(), ImGui::GetWindowSize(), input, {});
            ImGui::End();
        });
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return out;
    }

    void suspend(std::int64_t step) {
        frame_due = true;
        const auto out = draw(step);
        frame_due = false;
        REQUIRE(host.frame_suspended());
        REQUIRE_FALSE(out.published);
    }
};
} // namespace
} // namespace caliper_ui

TEST_CASE("a slow panel on a followed live run publishes each complete draw in its order") {
    caliper_ui::FollowedRun page;
    REQUIRE(page.draw(30).published);
    for (std::int64_t step = 30; step < 33; ++step) {
        page.suspend(step);
        // The next live step arrives before the script ends.
        const auto out = page.draw(step + 1);
        REQUIRE(out.published);
        CHECK(out.widgets.front().label == "Step " + std::to_string(step) + "##press");
    }
}

TEST_CASE("a press that the draw of an earlier live step read takes effect") {
    caliper_ui::FollowedRun page;
    page.input.panel_id = "probe";
    const auto initial = page.draw(30);
    REQUIRE(initial.published);
    REQUIRE_FALSE(initial.widgets.empty());
    CHECK(initial.widgets.front().label == "Step 30##press");

    caliper_ui::ControlPress press;
    press.offer("ui:probe:Step_30");
    page.suspend(30);
    // The same draw completes after the live cursor advances.
    const auto out = page.draw(40);
    REQUIRE(out.published);
    REQUIRE(press.finish());
    REQUIRE(out.cursor_writes.size() == 1);
    CHECK(out.cursor_writes.front().step == 30);
}
