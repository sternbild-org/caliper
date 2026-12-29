// Keep the plot style and input map in effect until the overlay and the series finish.
#include "runtime/interface_engine/ui_imgui_plot.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_text_regions.h"
#include "runtime/interface_engine/ui_theme_values.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <implot.h>
#include <implot_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_ui {
namespace {

constexpr int kPlotStyleColorCount = 11;

void pop_plot_style(bool& plot_pushed_font, bool& plot_pushed_colormap, int& pushed_colors, int& pushed_vars) {
    if (plot_pushed_font) {
        ImGui::PopFont();
        plot_pushed_font = false;
    }
    if (plot_pushed_colormap) {
        ImPlot::PopColormap();
        plot_pushed_colormap = false;
    }
    if (pushed_vars > 0) {
        ImPlot::PopStyleVar(pushed_vars);
        pushed_vars = 0;
    }
    if (pushed_colors > 0) {
        ImPlot::PopStyleColor(pushed_colors);
        pushed_colors = 0;
    }
}

void setup_plot_log_ticks(ImAxis axis, double lo, double hi) {
    if (!(lo > 0.0) || !(hi > lo))
        return;
    const int d0 = static_cast<int>(std::floor(std::log10(lo)));
    const int d1 = static_cast<int>(std::ceil(std::log10(hi)));
    const bool decades_only = (d1 - d0) > 4;
    std::vector<double> vals;
    std::vector<std::string> texts;
    for (int d = d0; d <= d1 && vals.size() < 160; ++d) {
        for (int m = 1; m <= 9; ++m) {
            const double t = m * std::pow(10.0, d);
            if (t < lo || t > hi)
                continue;
            const bool label = decades_only ? (m == 1) : (m == 1 || m == 2 || m == 5);
            if (decades_only && d1 - d0 > 12 && m != 1)
                continue;
            vals.push_back(t);
            if (label) {
                char buf[32];
                std::snprintf(buf, sizeof buf, "%.4g", t == 0.0 ? 0.0 : t);
                texts.emplace_back(buf);
            } else {
                texts.emplace_back();
            }
        }
    }
    if (vals.empty())
        return;
    std::vector<const char*> ptrs;
    ptrs.reserve(texts.size());
    for (const std::string& t : texts)
        ptrs.push_back(t.c_str());
    ImPlot::SetupAxisTicks(axis, vals.data(), static_cast<int>(vals.size()), ptrs.data(), true);
}

// A tick label that would cover the last visible one does not show, as with `labelOverlap` in Vega. The plot library hides
// each second label at most, thus the labels of a low plot covered each other.
void hide_covered_labels(ImPlotTicker& ticker, const ImPlotRange& range, float pixels, bool vertical, bool log) {
    const auto place = [log](double value) { return log ? std::log10(value) : value; };
    const auto length = [vertical](const ImPlotTick& tick) { return vertical ? tick.LabelSize.y : tick.LabelSize.x; };
    const double scale = pixels / (place(range.Max) - place(range.Min));
    const ImPlotTick* last = nullptr;
    for (ImPlotTick& tick : ticker.Ticks) {
        if (!tick.ShowLabel || tick.LabelSize.x <= 0.0f || !range.Contains(tick.PlotPos))
            continue;
        if (last && (place(tick.PlotPos) - place(last->PlotPos)) * scale < 0.5 * (length(tick) + length(*last)))
            tick.ShowLabel = false;
        else
            last = &tick;
    }
}

// The plot library calls the locator of an axis when it knows the size of the plot.
template <bool Log, bool OwnTicks>
void locate_ticks(ImPlotTicker& ticker, const ImPlotRange& range, float pixels, bool vertical, ImPlotFormatter formatter, void* data) {
    if constexpr (!OwnTicks)
        (Log ? ImPlot::Locator_Log10 : ImPlot::Locator_Default)(ticker, range, pixels, vertical, formatter, data);
    hide_covered_labels(ticker, range, pixels, vertical, Log);
}

ImPlotLocator tick_locator(bool log, bool own_ticks) {
    if (own_ticks)
        return log ? locate_ticks<true, true> : locate_ticks<false, true>;
    return log ? locate_ticks<true, false> : locate_ticks<false, false>;
}

}  // namespace

bool ImGuiPlot::begin(std::string_view title, const UiPlotOptions& opts, const UiLookColors& look,
                      ImRect panel, const UiPlotAppearanceHistory* history, ImGuiID body, UiTextRegions& regions) {
    thread_.check();
    const std::string title_str(title);
    const ImU32 ground = look.ground ? look.ground : sternbild::col::ground;
    const ImU32 deep = look.deep ? look.deep : sternbild::col::deep;
    const ImU32 plate = look.plate ? look.plate : sternbild::col::plate;
    const ImU32 rule = look.rule ? look.rule : sternbild::col::rule;
    const ImU32 rule_faint = look.rule_faint ? look.rule_faint : sternbild::col::rule_faint;
    const ImU32 text = look.text ? look.text : sternbild::col::parchment;
    const ImU32 secondary = look.secondary ? look.secondary : sternbild::col::secondary;
    const ImU32 faint = look.faint ? look.faint : sternbild::col::faint;
    const ImU32 line = look.line ? look.line : sternbild::col::parchment;
    const float s = (look.text_scale > 0.0f && std::isfinite(look.text_scale)) ? look.text_scale : 1.0f;

    plot_pushed_colors_ = 0;
    plot_pushed_vars_ = 0;
    plot_pushed_colormap_ = false;
    plot_pushed_font_ = false;

    if (opts.panel_style) {
        ImPlot::PushStyleColor(ImPlotCol_FrameBg, IM_COL32_BLACK_TRANS);
        ImPlot::PushStyleColor(ImPlotCol_PlotBg, deep);
        ImPlot::PushStyleColor(ImPlotCol_PlotBorder, rule);
        ImPlot::PushStyleColor(ImPlotCol_LegendBg, sternbild::with_alpha(ground, 230));
        ImPlot::PushStyleColor(ImPlotCol_LegendBorder, rule);
        ImPlot::PushStyleColor(ImPlotCol_LegendText, secondary);
        ImPlot::PushStyleColor(ImPlotCol_InlayText, secondary);
        ImPlot::PushStyleColor(ImPlotCol_AxisText, faint);
        ImPlot::PushStyleColor(ImPlotCol_AxisGrid, rule_faint);
        ImPlot::PushStyleColor(ImPlotCol_AxisTick, rule);
        plot_pushed_colors_ = 10;

        ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding, ImVec2(4.0f * s, 6.0f * s));
        ImPlot::PushStyleVar(ImPlotStyleVar_LabelPadding, ImVec2(5.0f * s, 4.0f * s));
        ImPlot::PushStyleVar(ImPlotStyleVar_MajorTickLen, ImVec2(4.0f * s, 4.0f * s));
        ImPlot::PushStyleVar(ImPlotStyleVar_MinorTickLen, ImVec2(2.0f * s, 2.0f * s));
        ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding, ImVec2(0.0f, 0.0f));
        ImPlot::PushStyleVar(ImPlotStyleVar_LegendPadding, ImVec2(8.0f * s, 8.0f * s));
        ImPlot::PushStyleVar(ImPlotStyleVar_LegendInnerPadding, ImVec2(6.0f * s, 4.0f * s));
        plot_pushed_vars_ = 7;

        plot_pushed_font_ = (look.mono_font != nullptr);
        if (plot_pushed_font_) {
            const float mono_sz = (look.mono_size > 1.0f ? look.mono_size : ImGui::GetFontSize()) - 1.0f;
            ImGui::PushFont(look.mono_font, std::max(8.0f, mono_sz));
        }
    } else {
        ImPlot::PushStyleColor(ImPlotCol_PlotBg, ground);
        ImPlot::PushStyleColor(ImPlotCol_FrameBg, ground);
        ImPlot::PushStyleColor(ImPlotCol_PlotBorder, rule_faint);
        ImPlot::PushStyleColor(ImPlotCol_AxisGrid, rule_faint);
        ImPlot::PushStyleColor(ImPlotCol_AxisTick, rule);
        ImPlot::PushStyleColor(ImPlotCol_AxisText, secondary);
        ImPlot::PushStyleColor(ImPlotCol_LegendBg, sternbild::with_alpha(plate, 235));
        ImPlot::PushStyleColor(ImPlotCol_LegendBorder, rule_faint);
        ImPlot::PushStyleColor(ImPlotCol_LegendText, text);
        ImPlot::PushStyleColor(ImPlotCol_TitleText, text);
        ImPlot::PushStyleColor(ImPlotCol_InlayText, secondary);
        plot_pushed_colors_ = kPlotStyleColorCount;

        ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding, ImVec2(4.0f, 6.0f));
        ImPlot::PushStyleVar(ImPlotStyleVar_LabelPadding, ImVec2(5.0f, 4.0f));
        ImPlot::PushStyleVar(ImPlotStyleVar_MajorTickLen, ImVec2(4.0f, 4.0f));
        ImPlot::PushStyleVar(ImPlotStyleVar_MinorTickLen, ImVec2(2.0f, 2.0f));
        ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding, ImVec2(0.0f, 0.05f));
        plot_pushed_vars_ = 5;

        constexpr const char* kSeriesCmapName = "__caliper_sternbild_series";
        std::array<ImU32, 13> series_cols{};
        series_cols[0] = line;
        for (std::size_t i = 0; i < 12; ++i)
            series_cols[i + 1] = static_cast<ImU32>(theme_series_color(i + 1));

        ImPlotColormap series_cmap = ImPlot::GetColormapIndex(kSeriesCmapName);
        if (series_cmap == -1) {
            series_cmap = ImPlot::AddColormap(
                kSeriesCmapName,
                series_cols.data(),
                static_cast<int>(series_cols.size()),
                /*qual=*/true);
        } else if (ImPlotContext* pctx = ImPlot::GetCurrentContext()) {
            auto& cdata = pctx->ColormapData;
            if (series_cmap >= 0 && series_cmap < cdata.Count &&
                cdata.GetKeyCount(series_cmap) == static_cast<int>(series_cols.size())) {
                bool dirty = false;
                const int key_off = cdata.KeyOffsets[series_cmap];
                for (int i = 0; i < static_cast<int>(series_cols.size()); ++i) {
                    const ImU32 want = series_cols[static_cast<std::size_t>(i)];
                    if (cdata.Keys[key_off + i] != want) {
                        cdata.Keys[key_off + i] = want;
                        dirty = true;
                    }
                }
                if (dirty)
                    cdata.RebuildTables();
            }
        }
        plot_pushed_colormap_ = (series_cmap != -1);
        if (plot_pushed_colormap_)
            ImPlot::PushColormap(series_cmap);

        plot_pushed_font_ = (look.ui_font != nullptr);
        if (plot_pushed_font_) {
            const float ui_sz = look.ui_size > 0.0f ? look.ui_size : ImGui::GetFontSize();
            ImGui::PushFont(look.ui_font, ui_sz);
        }
    }

    const float w = (opts.width == 0.0f) ? -1.0f : opts.width;
    const float h = (opts.height <= 0.0f) ? 180.0f : opts.height;
    ImPlotFlags flags = ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect;
    if (opts.panel_style)
        flags |= ImPlotFlags_NoTitle | ImPlotFlags_NoMouseText;
    if (opts.legend.has_value() && !*opts.legend)
        flags |= ImPlotFlags_NoLegend;
    if (opts.no_inputs)
        flags |= ImPlotFlags_NoInputs;

    const bool opened = ImPlot::BeginPlot(title_str.c_str(), ImVec2(w, h), flags);
    if (!opened) {
        pop_plot_style(plot_pushed_font_, plot_pushed_colormap_, plot_pushed_colors_, plot_pushed_vars_);
        return false;
    }

    auto& plot = *ImPlot::GetCurrentPlot();
    if (history && plot.Items.GetItemCount() == 0) {
        const auto saved = history->find({body, plot.ID});
        if (saved != history->end()) {
            // BeginItem assigns an automatic color only to a new item.
            // Restore the identities before the first item registers.
            plot.Items.ColormapIdx = saved->second.colormap_index;
            plot.Items.MarkerIdx = saved->second.marker_index;
            for (const auto& value : saved->second.items) {
                ImPlotItem& item = *plot.Items.GetOrAddItem(value.id);
                item.ID = value.id;
                item.Color = value.color;
                item.Marker = value.marker;
                item.Show = value.show;
            }
        }
    }

    const char* x_lbl = opts.x_label.empty() ? nullptr : opts.x_label.c_str();
    const char* y_lbl = opts.y_label.empty() ? nullptr : opts.y_label.c_str();
    const ImPlotAxisFlags x_flags =
        (!opts.x_min.has_value() && opts.auto_fit_x) ? ImPlotAxisFlags_AutoFit : ImPlotAxisFlags_None;
    const ImPlotAxisFlags y_flags =
        (!opts.y_min.has_value() && opts.auto_fit_y) ? ImPlotAxisFlags_AutoFit : ImPlotAxisFlags_None;
    ImPlot::SetupAxes(x_lbl, y_lbl, x_flags, y_flags);

    if (opts.x_log)
        ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Log10);
    if (opts.y_log)
        ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
    if (opts.panel_style && opts.legend.value_or(true))
        ImPlot::SetupLegend(ImPlotLocation_NorthEast);
    if (opts.log_ticks_x) {
        const double lo = opts.log_x_min.value_or(opts.x_min.value_or(0.0));
        const double hi = opts.log_x_max.value_or(opts.x_max.value_or(0.0));
        setup_plot_log_ticks(ImAxis_X1, lo, hi);
    }
    if (opts.log_ticks_y) {
        const double lo = opts.log_y_min.value_or(opts.y_min.value_or(0.0));
        const double hi = opts.log_y_max.value_or(opts.y_max.value_or(0.0));
        setup_plot_log_ticks(ImAxis_Y1, lo, hi);
    }
    plot.Axes[ImAxis_X1].Locator = tick_locator(opts.x_log, plot.Axes[ImAxis_X1].Ticker.TickCount() > 0);
    plot.Axes[ImAxis_Y1].Locator = tick_locator(opts.y_log, plot.Axes[ImAxis_Y1].Ticker.TickCount() > 0);
    if (opts.x_min.has_value() && opts.x_max.has_value())
        ImPlot::SetupAxisLimits(ImAxis_X1, *opts.x_min, *opts.x_max, ImPlotCond_Always);
    if (opts.y_min.has_value() && opts.y_max.has_value())
        ImPlot::SetupAxisLimits(ImAxis_Y1, *opts.y_min, *opts.y_max, ImPlotCond_Always);

    active_plot_title_ = title_str;
    plot_style_active_ = true;
    plot_no_inputs_ = opts.no_inputs;
    plot_tool_active_ = false;
    plot_explicit_x_span_ = (opts.x_min.has_value() && opts.x_max.has_value())
        ? std::optional<double>(std::fabs(*opts.x_max - *opts.x_min))
        : std::nullopt;
    plot_explicit_y_span_ = (opts.y_min.has_value() && opts.y_max.has_value())
        ? std::optional<double>(std::fabs(*opts.y_max - *opts.y_min))
        : std::nullopt;
    plot_pan_suppressed_ = next_plot_suppress_pan_;
    next_plot_suppress_pan_ = false;
    plot_capture_active_ = next_plot_capture_active_;
    next_plot_capture_active_ = false;
    plot_input_map_saved_ = false;
    plot_has_pre_pan_limits_ = false;
    regions.begin_plot();

    // Snapshot pre-input axis ranges and optionally suppress ImPlot navigation
    // before GetPlotPos() locks setup and runs ImPlot::UpdateInput().
    ImPlotContext* gp = ImPlot::GetCurrentContext();
    if (gp && gp->CurrentPlot && gp->CurrentPlot->Initialized) {
        plot_pre_pan_x_min_ = gp->CurrentPlot->Axes[ImAxis_X1].Range.Min;
        plot_pre_pan_x_max_ = gp->CurrentPlot->Axes[ImAxis_X1].Range.Max;
        plot_pre_pan_y_min_ = gp->CurrentPlot->Axes[ImAxis_Y1].Range.Min;
        plot_pre_pan_y_max_ = gp->CurrentPlot->Axes[ImAxis_Y1].Range.Max;
        plot_has_pre_pan_limits_ = true;
    }
    if ((plot_pan_suppressed_ || plot_capture_active_) && gp) {
        saved_plot_input_map_ = gp->InputMap;
        plot_input_map_saved_ = true;
        constexpr int kAllMods = ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiMod_Alt | ImGuiMod_Super;
        if (plot_pan_suppressed_) {
            gp->InputMap.PanMod = kAllMods;
            gp->InputMap.SelectMod = kAllMods;
        }
        if (plot_capture_active_) {
            gp->InputMap.ZoomMod = kAllMods;
            gp->InputMap.ZoomRate = 0.0f;
        }
    }

    // Mask ImPlot double-click fit safely while a gesture capture is active
    // without indexing MouseDoubleClicked with a negative button index.
    bool saved_double_click_fit = false;
    int saved_double_click_btn = -1;
    if (plot_capture_active_ && gp && ImGui::GetCurrentContext()) {
        ImGuiIO& io = ImGui::GetIO();
        const int fit_btn = gp->InputMap.Fit;
        if (fit_btn >= 0 && fit_btn < IM_ARRAYSIZE(io.MouseDoubleClicked)) {
            saved_double_click_fit = io.MouseDoubleClicked[fit_btn];
            saved_double_click_btn = fit_btn;
            io.MouseDoubleClicked[fit_btn] = false;
        }
    }

    // Finalize ImPlot layout/axes and bind VectorSurface to the inner plot rectangle.
    const ImVec2 plot_pos = ImPlot::GetPlotPos();
    const ImVec2 plot_size = ImPlot::GetPlotSize();

    if (saved_double_click_btn >= 0 && ImGui::GetCurrentContext())
        ImGui::GetIO().MouseDoubleClicked[saved_double_click_btn] = saved_double_click_fit;

    const ImVec2 rmin = plot_pos;
    const ImVec2 rmax(
        plot_pos.x + std::max(0.0f, plot_size.x),
        plot_pos.y + std::max(0.0f, plot_size.y));

    plot_rect_min_ = rmin;
    plot_rect_max_ = rmax;
    plot_clip_min_ = ImVec2(std::max(rmin.x, panel.Min.x), std::max(rmin.y, panel.Min.y));
    plot_clip_max_ = ImVec2(std::min(rmax.x, panel.Max.x), std::min(rmax.y, panel.Max.y));

    return true;
}

void ImGuiPlot::end_plot(ImPlotContext& context, UiPlotAppearanceHistory* history, ImGuiID body) {
    thread_.check();
    ImPlotPlot& plot = *context.CurrentPlot;
    ImPlot::EndPlot();

    if (history && plot.Items.GetItemCount() > 0) {
        auto& saved = (*history)[{body, plot.ID}];
        saved.colormap_index = plot.Items.ColormapIdx;
        saved.marker_index = plot.Items.MarkerIdx;
        saved.items.resize(plot.Items.GetItemCount());
        for (int i = 0; i < plot.Items.GetItemCount(); ++i) {
            const ImPlotItem& item = *plot.Items.GetItemByIndex(i);
            saved.items[i] = {item.ID, item.Color, item.Marker, item.Show};
        }
    }
}

void ImGuiPlot::close() {
    thread_.check();
    pop_plot_style(plot_pushed_font_, plot_pushed_colormap_, plot_pushed_colors_, plot_pushed_vars_);
    restore_input_map();
    plot_style_active_ = false;
    plot_tool_active_ = false;
    plot_pan_suppressed_ = false;
    plot_capture_active_ = false;
    plot_has_pre_pan_limits_ = false;
    active_plot_title_.clear();
}

void ImGuiPlot::restore_input_map() {
    thread_.check();
    if (!plot_input_map_saved_)
        return;
    if (ImPlotContext* gp = ImPlot::GetCurrentContext())
        gp->InputMap = saved_plot_input_map_;
    plot_input_map_saved_ = false;
}

void ImGuiPlot::suppress_navigation() {
    thread_.check();
    plot_tool_active_ = true;
    if (ImPlotContext* gp = ImPlot::GetCurrentContext(); gp && gp->CurrentPlot) {
        ImPlotPlot& plot = *gp->CurrentPlot;
        if ((!plot_pan_suppressed_ || !plot_capture_active_) && plot_has_pre_pan_limits_) {
            plot.Axes[ImAxis_X1].SetRange(plot_pre_pan_x_min_, plot_pre_pan_x_max_);
            plot.Axes[ImAxis_Y1].SetRange(plot_pre_pan_y_min_, plot_pre_pan_y_max_);
            plot.Axes[ImAxis_X1].UpdateTransformCache();
            plot.Axes[ImAxis_Y1].UpdateTransformCache();
        }
        if (plot.Initialized) {
            bool any_autofit = false;
            for (int i = 0; i < ImAxis_COUNT; ++i) {
                if (!plot.Axes[i].IsAutoFitting())
                    plot.Axes[i].FitThisFrame = false;
                else if (plot.Axes[i].FitThisFrame)
                    any_autofit = true;
            }
            if (!any_autofit)
                plot.FitThisFrame = false;
        }
        if (!plot_input_map_saved_) {
            saved_plot_input_map_ = gp->InputMap;
            plot_input_map_saved_ = true;
        }
        constexpr int kAllMods = ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiMod_Alt | ImGuiMod_Super;
        gp->InputMap.PanMod = kAllMods;
        gp->InputMap.SelectMod = kAllMods;
        gp->InputMap.ZoomMod = kAllMods;
        gp->InputMap.ZoomRate = 0.0f;
        plot.Held = false;
        plot.Selecting = false;
        plot_pan_suppressed_ = true;
        plot_capture_active_ = true;
    }
}

}  // namespace caliper_ui
