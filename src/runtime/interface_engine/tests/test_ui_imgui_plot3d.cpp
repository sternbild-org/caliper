// A piece can release its 3-D context without a change to the caller's context.
#include "runtime/interface_engine/ui_imgui_plot3d.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <implot3d.h>

TEST_CASE("a 3-D point plot copies the parent style and keeps its own context") {
    auto* previous_ui = ImGui::GetCurrentContext();
    auto* ui = ImGui::CreateContext();
    ImGui::SetCurrentContext(ui);
    auto* previous = ImPlot3D::GetCurrentContext();
    auto* host = ImPlot3D::CreateContext();
    ImPlot3D::SetCurrentContext(host);
    ImPlot3D::GetStyle().ViewScaleFactor = 2;
    {
        caliper_ui::UiPlot3DStore piece;
        piece.create();
        piece.prepare(host);
        piece.select();
        CHECK(ImPlot3D::GetCurrentContext() != host);
        CHECK(ImPlot3D::GetStyle().ViewScaleFactor == 2);
        ImPlot3D::GetStyle().ViewScaleFactor = 1;
        ImPlot3D::SetCurrentContext(host);
        CHECK(ImPlot3D::GetStyle().ViewScaleFactor == 2);
        piece.destroy();
    }
    CHECK(ImPlot3D::GetCurrentContext() == host);
    ImPlot3D::DestroyContext(host);
    ImPlot3D::SetCurrentContext(previous);
    ImGui::DestroyContext(ui);
    ImGui::SetCurrentContext(previous_ui);
}
