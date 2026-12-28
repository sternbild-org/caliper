// A plot owns its style, bounds and temporary changes to the ImPlot input map.
// The piece thread borrows the appearance history. The backend draws series and records marks.
// If ImPlot cannot open the plot, begin releases the style and returns false.
#pragma once

#include "protocol/base/thread_role.h"
#include "runtime/interface_engine/ui_backend.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

struct UiLookColors;
class UiTextRegions;

struct UiPlotItemAppearance {
    ImGuiID id;
    ImU32 color;
    ImPlotMarker marker;
    bool show;
};

struct UiPlotAppearance {
    int colormap_index = 0;
    int marker_index = 0;
    std::vector<UiPlotItemAppearance> items;
};

using UiPlotAppearanceHistory = std::map<std::pair<ImGuiID, ImGuiID>, UiPlotAppearance>;

class ImGuiPlot {
public:
    bool begin(std::string_view title, const UiPlotOptions& opts, const UiLookColors& look,
               ImRect panel, const UiPlotAppearanceHistory* history, ImGuiID body, UiTextRegions& regions);
    void end_plot(ImPlotContext& context, UiPlotAppearanceHistory* history, ImGuiID body);
    void close();
    void restore_input_map();
    void suppress_navigation();
    void suppress_next_pan(bool suppress) { thread_.check(); next_plot_suppress_pan_ = suppress; }
    void capture_next_input(bool active) { thread_.check(); next_plot_capture_active_ = active; }
    void activate_tool() { thread_.check(); plot_tool_active_ = true; }

    bool active() const { thread_.check(); return plot_style_active_; }
    bool tool_active() const { thread_.check(); return plot_tool_active_; }
    bool no_inputs() const { thread_.check(); return plot_no_inputs_; }
    std::string title() const { thread_.check(); return active_plot_title_; }
    ImRect bounds() const { thread_.check(); return {plot_rect_min_, plot_rect_max_}; }
    ImRect clip() const { thread_.check(); return {plot_clip_min_, plot_clip_max_}; }
    std::optional<double> x_span() const { thread_.check(); return plot_explicit_x_span_; }
    std::optional<double> y_span() const { thread_.check(); return plot_explicit_y_span_; }

private:
    caliper_host::ThreadRole thread_;
    std::string active_plot_title_ CALIPER_GUARDED_BY(thread_);
    bool plot_style_active_ CALIPER_GUARDED_BY(thread_) = false;
    bool plot_no_inputs_ CALIPER_GUARDED_BY(thread_) = false;
    bool plot_pushed_font_ CALIPER_GUARDED_BY(thread_) = false;
    bool plot_pushed_colormap_ CALIPER_GUARDED_BY(thread_) = false;
    int plot_pushed_colors_ CALIPER_GUARDED_BY(thread_) = 0;
    int plot_pushed_vars_ CALIPER_GUARDED_BY(thread_) = 0;
    bool plot_tool_active_ CALIPER_GUARDED_BY(thread_) = false;
    std::optional<double> plot_explicit_x_span_ CALIPER_GUARDED_BY(thread_);
    std::optional<double> plot_explicit_y_span_ CALIPER_GUARDED_BY(thread_);
    bool next_plot_suppress_pan_ CALIPER_GUARDED_BY(thread_) = false;
    bool plot_pan_suppressed_ CALIPER_GUARDED_BY(thread_) = false;
    bool next_plot_capture_active_ CALIPER_GUARDED_BY(thread_) = false;
    bool plot_capture_active_ CALIPER_GUARDED_BY(thread_) = false;
    bool plot_input_map_saved_ CALIPER_GUARDED_BY(thread_) = false;
    ImPlotInputMap saved_plot_input_map_ CALIPER_GUARDED_BY(thread_){};
    bool plot_has_pre_pan_limits_ CALIPER_GUARDED_BY(thread_) = false;
    double plot_pre_pan_x_min_ CALIPER_GUARDED_BY(thread_) = 0.0;
    double plot_pre_pan_x_max_ CALIPER_GUARDED_BY(thread_) = 1.0;
    double plot_pre_pan_y_min_ CALIPER_GUARDED_BY(thread_) = 0.0;
    double plot_pre_pan_y_max_ CALIPER_GUARDED_BY(thread_) = 1.0;
    ImVec2 plot_rect_min_ CALIPER_GUARDED_BY(thread_){0.0f, 0.0f};
    ImVec2 plot_rect_max_ CALIPER_GUARDED_BY(thread_){0.0f, 0.0f};
    ImVec2 plot_clip_min_ CALIPER_GUARDED_BY(thread_){0.0f, 0.0f};
    ImVec2 plot_clip_max_ CALIPER_GUARDED_BY(thread_){0.0f, 0.0f};
};

}  // namespace caliper_ui
