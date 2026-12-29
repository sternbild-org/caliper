// A captured gesture must release the input map for the next plot, and the tick labels of a plot must not cover each other.
#include "runtime/interface_engine/ui_imgui_plot.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_text_regions.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <implot.h>
#include <implot_internal.h>

#include <cmath>
#include <vector>

namespace {

struct PlotFrame {
    ImGuiContext* previous_ui = ImGui::GetCurrentContext();
    ImPlotContext* previous_plot = ImPlot::GetCurrentContext();
    ImGuiContext* ui = ImGui::CreateContext();
    ImPlotContext* context = nullptr;
    caliper_ui::UiTextRegions regions;
    caliper_ui::ImGuiPlot plot;

    PlotFrame() {
        ImGui::SetCurrentContext(ui);
        context = ImPlot::CreateContext();
        ImPlot::SetCurrentContext(context);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(640, 480);
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Plot input");
    }

    ~PlotFrame() {
        ImGui::End();
        ImGui::EndFrame();
        ImPlot::DestroyContext(context);
        ImPlot::SetCurrentContext(previous_plot);
        ImGui::DestroyContext(ui);
        ImGui::SetCurrentContext(previous_ui);
    }

    bool begin(const caliper_ui::UiPlotOptions& opts) {
        ImGui::SetCursorPos(ImVec2(0, 0));
        return plot.begin("Series", opts, {}, ImRect({0, 0}, ImGui::GetIO().DisplaySize), nullptr, 0, regions);
    }

    void end() {
        plot.end_plot(*context, nullptr, 0);
        plot.close();
    }
};

// The values of the ticks that show a label. No label covers the one before it.
std::vector<double> shown_labels(const ImPlotAxis& axis) {
    std::vector<double> values;
    const ImPlotTick* last = nullptr;
    for (const ImPlotTick& tick : axis.Ticker.Ticks) {
        if (!tick.ShowLabel || tick.LabelSize.x <= 0.0f) continue;
        if (last) {
            const float distance = std::fabs(tick.PixelPos - last->PixelPos);
            const float both = axis.Vertical ? tick.LabelSize.y + last->LabelSize.y : tick.LabelSize.x + last->LabelSize.x;
            CHECK(distance >= 0.5f * both - 1.0f);    // A tick stands on a whole pixel.
        }
        values.push_back(tick.PlotPos);
        last = &tick;
    }
    return values;
}

}  // namespace

TEST_CASE("a captured plot restores the previous zoom rate and modifiers") {
    PlotFrame frame;
    const ImPlotInputMap saved = ImPlot::GetInputMap();
    frame.plot.capture_next_input(true);
    frame.plot.suppress_next_pan(true);
    const bool open = frame.begin({});
    CHECK(open);
    if (open) {
        CHECK(ImPlot::GetInputMap().ZoomRate == 0.0f);
        frame.end();
        CHECK(ImPlot::GetInputMap().ZoomRate == saved.ZoomRate);
        CHECK(ImPlot::GetInputMap().ZoomMod == saved.ZoomMod);
        CHECK(ImPlot::GetInputMap().PanMod == saved.PanMod);
        CHECK(ImPlot::GetInputMap().SelectMod == saved.SelectMod);
    }
}

TEST_CASE("a tick label with room shows, and one that would cover the last visible label does not") {
    PlotFrame frame;
    const auto labels = [&](caliper_ui::UiPlotOptions opts, float height) {
        opts.width = 600.0f;
        opts.height = height;
        REQUIRE(frame.begin(opts));
        const auto values = shown_labels(ImPlot::GetCurrentPlot()->Axes[ImAxis_Y1]);
        shown_labels(ImPlot::GetCurrentPlot()->Axes[ImAxis_X1]);
        frame.end();
        return values;
    };
    caliper_ui::UiPlotOptions linear;
    linear.x_min = linear.y_min = 0.0;
    linear.x_max = linear.y_max = 10.0;
    CHECK(labels(linear, 400.0f) == std::vector<double>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10});
    CHECK(labels(linear, 100.0f) == std::vector<double>{0, 4, 8});
    CHECK(labels(linear, 70.0f) == std::vector<double>{0, 6});

    caliper_ui::UiPlotOptions log;
    log.y_log = log.log_ticks_y = true;
    log.y_min = 1.0;
    log.y_max = 100.0;
    CHECK(labels(log, 400.0f) == std::vector<double>{1, 2, 5, 10, 20, 50, 100});
    CHECK(labels(log, 100.0f) == std::vector<double>{1, 5, 20, 100});
}
