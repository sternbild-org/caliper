// A captured gesture must release the input map for the next plot.
#include "runtime/interface_engine/ui_imgui_plot.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_text_regions.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <implot.h>

TEST_CASE("a captured plot restores the previous zoom rate and modifiers") {
    auto* previous_ui = ImGui::GetCurrentContext();
    auto* ui = ImGui::CreateContext();
    ImGui::SetCurrentContext(ui);
    auto* previous_plot = ImPlot::GetCurrentContext();
    auto* context = ImPlot::CreateContext();
    ImPlot::SetCurrentContext(context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(640, 480);
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("Plot input");
    const ImPlotInputMap saved = ImPlot::GetInputMap();
    caliper_ui::UiTextRegions regions;
    caliper_ui::ImGuiPlot plot;
    plot.capture_next_input(true);
    plot.suppress_next_pan(true);
    const bool open = plot.begin("Series", {}, {}, ImRect({0, 0}, io.DisplaySize), nullptr, 0, regions);
    CHECK(open);
    if (open) {
        CHECK(ImPlot::GetInputMap().ZoomRate == 0.0f);
        plot.end_plot(*context, nullptr, 0);
        plot.close();
        CHECK(ImPlot::GetInputMap().ZoomRate == saved.ZoomRate);
        CHECK(ImPlot::GetInputMap().ZoomMod == saved.ZoomMod);
        CHECK(ImPlot::GetInputMap().PanMod == saved.PanMod);
        CHECK(ImPlot::GetInputMap().SelectMod == saved.SelectMod);
    }
    ImGui::End();
    ImGui::EndFrame();
    ImPlot::DestroyContext(context);
    ImPlot::SetCurrentContext(previous_plot);
    ImGui::DestroyContext(ui);
    ImGui::SetCurrentContext(previous_ui);
}
