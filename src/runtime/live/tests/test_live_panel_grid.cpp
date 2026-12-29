// A replacement panel must receive a cell even when the panel count stays the same.
#include "runtime/live/live_panel_grid.h"

#include "runtime/embed/embed_core.h"
#include "runtime/live/live_panel_store.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <memory>

namespace caliper_live_views {

TEST_CASE("a replacement panel joins the grid at the same canvas size") {
    CaliperLiveViewsState state;
    CaliperCore core;
    core.live_views = &state;
    // The smaller reference canvas from UI Principles.
    core.canvas_w = 1440;
    core.canvas_h = 900;
    state.views.push_back(std::make_unique<View>("loss", CALIPER_LIVE_KIND_SERIES));
    layout_views(&core);
    const auto original = state.grid_gen;
    REQUIRE(original != 0);
    state.views.front() = std::make_unique<View>("loss", CALIPER_LIVE_KIND_SERIES);
    layout_views(&core);
    CHECK(state.grid_gen != original);
    CHECK(state.views.front()->cell_gen == state.grid_gen);
}

// ImGui keeps a window by its name, thus the grid must leave it alone after a change of the data kind.
TEST_CASE("a window that the person placed keeps its place when another kind of data replaces the panel") {
    HeadlessLandingUi ui;
    CaliperLiveViewsState state;
    CaliperCore core;
    core.live_views = &state;
    core.canvas_w = (int)ui.kWidth;
    core.canvas_h = (int)ui.kHeight;
    for (const char* name : {"signal", "loss"}) store_panel(&core, std::make_unique<View>(name, CALIPER_LIVE_KIND_SERIES));
    ImRect shown[2];
    ImGuiID docks[2] = {};
    const auto draw = [&] {
        layout_views(&core);
        for (int i = 0; i < 2; ++i) {
            const std::string name = state.views[i]->name;
            CHECK(window_before(&core, name));
            ImGui::Begin(name.c_str(), nullptr, window_flags());
            window_after(&core, name);
            shown[i] = ImGui::GetCurrentWindow()->Rect();
            docks[i] = ImGui::GetWindowDockID();
            ImGui::End();
        }
    };
    const auto replace = [&](int32_t kind) { store_panel(&core, std::make_unique<View>("signal", kind)); };
    ui.frame(draw);
    ui.frame(draw);
    const ImRect cell = shown[0], other = shown[1];
    ImGuiID dock = 0;
    SUBCASE("no change by the person") {}
    SUBCASE("moved") { ImGui::SetWindowPos("signal", ImVec2(cell.Min.x + 40, cell.Min.y + 30)); }
    SUBCASE("resized") { ImGui::SetWindowSize("signal", ImVec2(cell.GetWidth() / 2, cell.GetHeight() / 2)); }
    SUBCASE("docked") {
        ui.frame([&] {
            dock = ImGui::DockSpaceOverViewport();
            ImGui::SetNextWindowDockID(dock);
            draw();
        });
    }
    const auto next = [&] {
        ui.frame([&] {
            if (dock) ImGui::DockSpaceOverViewport();
            draw();
        });
    };
    next();
    const ImRect placed = shown[0];
    REQUIRE(docks[0] == dock);
    const auto keeps_place = [&] {
        next();
        CHECK(docks[0] == dock);
        CHECK(shown[0].Min.x == placed.Min.x);
        CHECK(shown[0].Min.y == placed.Min.y);
        CHECK(shown[0].Max.x == placed.Max.x);
        CHECK(shown[0].Max.y == placed.Max.y);
        CHECK(shown[1].Min.x == other.Min.x);
    };
    replace(CALIPER_LIVE_KIND_HISTOGRAM);
    keeps_place();
    replace(kKindAudio);   // audio has no window
    layout_views(&core);
    replace(CALIPER_LIVE_KIND_SERIES);
    keeps_place();
}

}  // namespace caliper_live_views
