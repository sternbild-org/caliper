// Fit the point cloud to the plot and track each right-button press by plot ID.
#include "runtime/interface_engine/ui_imgui_plot3d.h"

#include "runtime/interface_engine/ui_point_source.h"
#include "runtime/scene/camera_defaults.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <implot3d.h>
#include <implot3d_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {
namespace {

// The same normalized box and orthographic scale as the original points panel.
float plot3d_view_factor(const ImVec2& size, const ImPlot3DPlot& plot) {
    const ImPlot3DPoint scale = plot.GetBoxScale();
    double mx = 0.0, my = 0.0;
    for (int i = 0; i < 8; ++i) {
        const ImPlot3DPoint corner((i & 1 ? 0.5 : -0.5) * scale.x, (i & 2 ? 0.5 : -0.5) * scale.y,
                                   (i & 4 ? 0.5 : -0.5) * scale.z);
        const ImPlot3DPoint q = plot.Rotation * corner;
        mx = std::max(mx, std::fabs(q.x));
        my = std::max(my, std::fabs(q.y));
    }
    if (mx <= 0 || my <= 0) return 1.0f;
    const double want = std::min(0.84 * size.x / (2.0 * mx), 0.84 * size.y / (2.0 * my));
    return static_cast<float>(std::clamp(want / (std::min(size.x, size.y) / 1.8), 0.5, 4.0));
}

}  // namespace

void UiPlot3DStore::create() {
    if (!context_)
        context_.reset(ImPlot3D::CreateContext());
}

void UiPlot3DStore::destroy() {
    context_.reset();
}

void UiPlot3DStore::select() const {
    ImPlot3D::SetCurrentContext(context_.get());
}

void UiPlot3DStore::prepare(ImPlot3DContext* parent) {
    if (parent) {
        auto& source = parent->ColormapData;
        auto& target = context_->ColormapData;
        auto& style = context_->Style;
        style = parent->Style;
        const auto colormap = style.Colormap;
        const char* name = source.GetName(colormap);
        int mapped = target.GetIndex(name);
        if (mapped < 0)
            mapped = target.Append(name, source.GetKeys(colormap), source.GetKeyCount(colormap), source.IsQual(colormap));
        style.Colormap = mapped;
    }
}

std::optional<UiPlot3DView> UiPlot3DStore::draw(
    std::string_view label, const UiPlotSourcePoints& pts, const UiPlot3DOptions& opts,
    const UiLookColors& look, ImVec2 size) {
    draw_thread_.check();
    std::optional<UiPlot3DView> view;
    ImPlot3DContext* previous = ImPlot3D::GetCurrentContext();
    create();
    select();
    ImPlot3D::PushStyleColor(ImPlot3DCol_FrameBg, IM_COL32_BLACK_TRANS);
    ImPlot3D::PushStyleColor(ImPlot3DCol_PlotBg, look.deep);
    ImPlot3D::PushStyleColor(ImPlot3DCol_PlotBorder, look.rule);
    ImPlot3D::PushStyleColor(ImPlot3DCol_AxisText, look.faint);
    ImPlot3D::PushStyleColor(ImPlot3DCol_AxisGrid, look.rule_faint);
    ImPlot3D::PushStyleColor(ImPlot3DCol_AxisTick, look.rule);
    ImGui::PushFont(look.mono_font, look.mono_size);
    ImPlot3D::PushStyleVar(ImPlot3DStyleVar_ViewScaleFactor, 1.0f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const std::string id(label);
    if (ImPlot3D::BeginPlot(id.c_str(), size,
            ImPlot3DFlags_NoTitle | ImPlot3DFlags_NoLegend | ImPlot3DFlags_NoMouseText | ImPlot3DFlags_NoMenus)) {
        auto* box = ImPlot3D::GetCurrentPlot();
        ImPlot3D::SetupAxes(opts.x_label.empty() ? nullptr : opts.x_label.c_str(),
                            opts.y_label.empty() ? nullptr : opts.y_label.c_str(),
                            opts.z_label.empty() ? nullptr : opts.z_label.c_str());
        ImPlot3D::GetStyle().ViewScaleFactor = plot3d_view_factor(size, *box);
        std::vector<float> xs, ys, zs, sizes;
        std::vector<ImU32> colors;
        const float base = 0.5f * pts.size.value_or(5.0f);
        const ImU32 color = pts.color.value_or(look.flat_point ? look.flat_point : sternbild::col::flat_point);
        source_points(pts, true, color, [&](double x, double y, double z, ImU32 col, float scale) {
            xs.push_back(static_cast<float>(x)); ys.push_back(static_cast<float>(y)); zs.push_back(static_cast<float>(z));
            colors.push_back(col); sizes.push_back(base * scale);
        });
        if (opts.fit && !xs.empty()) {
            auto fit = [](const std::vector<float>& values) {
                const auto ends = std::minmax_element(values.begin(), values.end());
                const double lo = *ends.first, hi = *ends.second;
                const double pad = hi > lo ? (hi - lo) * 0.02 : 0.5;
                return std::pair<double, double>{lo - pad, hi + pad};
            };
            const auto x = fit(xs), y = fit(ys), z = fit(zs);
            ImPlot3D::SetupAxesLimits(x.first, x.second, y.first, y.second, z.first, z.second, ImPlot3DCond_Always);
        }
        auto& press = presses_[box->ID];
        auto rotation = [&] { return std::array<double, 4>{box->Rotation.x, box->Rotation.y, box->Rotation.z, box->Rotation.w}; };
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && ImGui::IsWindowHovered() &&
            ImGui::IsMouseHoveringRect(pos, ImVec2(pos.x + size.x, pos.y + size.y))) {
            press.down = true;
            press.restorable = !ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Right);
            press.max_d2 = 0;
            press.start = press.last = rotation();
        }
        if (press.down) {
            if (press.last != rotation() || box->AnimationTime > 0) press.restorable = false;
            if (ImGui::IsMousePosValid()) {
                const auto& io = ImGui::GetIO();
                const float dx = io.MousePos.x - io.MouseClickedPos[ImGuiMouseButton_Right].x;
                const float dy = io.MousePos.y - io.MouseClickedPos[ImGuiMouseButton_Right].y;
                press.max_d2 = std::max(press.max_d2, dx * dx + dy * dy);
            }
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                if (press.restorable && caliper_scene::camera_press_is_click(press.max_d2))
                    box->Rotation = ImPlot3DQuat(press.start[0], press.start[1], press.start[2], press.start[3]);
                press.down = false;
            }
        }
        ImPlot3DSpec spec;
        spec.Marker = ImPlot3DMarker_Square;
        spec.MarkerSize = base;
        spec.FillAlpha = 1.0f;
        spec.LineWeight = 0;
        spec.MarkerFillColors = spec.MarkerLineColors = colors.data();
        spec.MarkerSizes = sizes.data();
        ImPlot3D::PlotScatter("##points", xs.data(), ys.data(), zs.data(), static_cast<int>(xs.size()), spec);
        ImPlot3D::EndPlot();
        if (press.down && box->AnimationTime > 0) press.restorable = false;
        press.last = rotation();
        view = UiPlot3DView{id, {pos.x, pos.y, size.x, size.y}, rotation()};
    }
    ImPlot3D::PopStyleVar();
    ImGui::PopFont();
    ImPlot3D::PopStyleColor(6);
    ImPlot3D::SetCurrentContext(previous);
    return view;
}

}  // namespace caliper_ui
