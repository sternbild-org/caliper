// Check the three bindings after an early restore and at the end of a scope.
#include "runtime/interface_engine/ui_piece_context_scope.h"

#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <implot.h>
#include <implot3d.h>

TEST_CASE("a piece scope restores the caller's three contexts together") {
    caliper_ui::test::ImGuiFrame frame;
    const caliper_ui::UiPieceContextScope caller;
    auto* gui = ImGui::GetCurrentContext();
    auto* plot = ImPlot::CreateContext();
    ImPlot::SetCurrentContext(plot);
    auto* plot3d = ImPlot3D::CreateContext();
    ImPlot3D::SetCurrentContext(plot3d);
    {
        const caliper_ui::UiPieceContextScope scope;
        caller.restore();
        scope.restore();
        CHECK(ImPlot::GetCurrentContext() == plot);
        CHECK(ImPlot3D::GetCurrentContext() == plot3d);
        ImGui::SetCurrentContext(nullptr);
        ImPlot::SetCurrentContext(nullptr);
        ImPlot3D::SetCurrentContext(nullptr);
    }
    CHECK(ImGui::GetCurrentContext() == gui);
    CHECK(ImPlot::GetCurrentContext() == plot);
    CHECK(ImPlot3D::GetCurrentContext() == plot3d);
    ImPlot3D::DestroyContext(plot3d);
    ImPlot::DestroyContext(plot);
}
