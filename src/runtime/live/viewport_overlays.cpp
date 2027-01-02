// Reserve space for the note, scale and axes before the scene labels.
#include "runtime/live/viewport_overlays.h"

#include "runtime/live/live_scene.h"
#include "runtime/live/scene_overlays.h"
#include "runtime/scene/camera.h"
#include "runtime/scene/label_layout.h"
#include "runtime/scene/labels.h"
#include "runtime/scene/scale_bar.h"
#include "runtime/ui/sternbild_theme.h"

#if defined(CALIPER_HAVE_DRAW)
#include "runtime/draw/draw_runtime.h"
#endif

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace caliper_live_views {
namespace {

caliper_host::LabelRect draw_viewport_axes_mark(ImDrawList* dl, const SceneView& view, ImVec2 corner) {
    const caliper_scene::ViewCamera cam = view.effective_camera();
    if (std::holds_alternative<caliper_scene::PanZoom>(cam) || !view.width() || !view.height())
        return {};
    const caliper_scene::CameraMatrices m =
        caliper_scene::camera_matrices(cam, view.tree(), view.width(), view.height());
    if (!m.ok)
        return {};
    const float font = ImGui::GetFontSize();
    const float len = std::round(1.6f * font);
    const float margin = std::round(0.8f * font);
    const ImVec2 c(corner.x - margin - len - font * 0.5f, corner.y - margin - len - font * 0.5f);
    struct Arrow {
        float dx, dy, depth;
        const char* name;
        ImU32 color;
    };
    Arrow arrows[3] = {
        {0, 0, 0, "x", sternbild::col::axis_x},
        {0, 0, 0, "y", sternbild::col::axis_y},
        {0, 0, 0, "z", sternbild::col::axis_z},
    };
    for (int i = 0; i < 3; ++i) {
        arrows[i].dx = static_cast<float>(m.view.at(0, i));
        arrows[i].dy = -static_cast<float>(m.view.at(1, i));
        arrows[i].depth = static_cast<float>(m.view.at(2, i));
        if (!std::isfinite(arrows[i].dx) || !std::isfinite(arrows[i].dy) || !std::isfinite(arrows[i].depth))
            return {};
    }
    std::sort(std::begin(arrows), std::end(arrows), [](const Arrow& a, const Arrow& b) {
        return a.depth < b.depth;
    });
    const ImU32 shade = sternbild::col::shade(140);
    dl->AddCircleFilled(c, len + font * 0.5f, sternbild::col::shade(70));
    for (const Arrow& a : arrows) {
        const ImVec2 tip(c.x + a.dx * len, c.y + a.dy * len);
        dl->AddLine(c, tip, shade, 4.0f);
        dl->AddLine(c, tip, a.color, 2.0f);
        const ImVec2 ts = ImGui::CalcTextSize(a.name);
        const ImVec2 at(
            std::round(c.x + a.dx * (len + font * 0.45f) - ts.x * 0.5f),
            std::round(c.y + a.dy * (len + font * 0.45f) - ts.y * 0.5f));
        dl->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), shade, a.name);
        dl->AddText(at, a.color, a.name);
    }
    const float r = len + font;
    return {c.x - r, c.y - r, c.x + r, c.y + r};
}

}  // namespace

void draw_viewport_overlays(
    ImDrawList* dl,
    const SceneView& view,
    ImVec2 p0,
    ImVec2 p1,
    const caliper_ui::UiSceneOpts& opts,
    const caliper_ui::UiLookColors& look,
    PointLabelPositions* positions) {
    const ImVec2 size(p1.x - p0.x, p1.y - p0.y);
    std::vector<caliper_host::LabelRect> keep_clear;

    if (!view.notes().empty()) {
        const std::string& message = view.notes().back();
        const float pad = 5.0f;
        const ImVec2 text = ImGui::CalcTextSize(message.c_str());
        const ImVec2 top(p0.x + pad, std::max(p0.y, p1.y - text.y - 2.0f * pad));
        const ImU32 bg = look.deep ? look.deep : sternbild::col::deep;
        dl->AddRectFilled(top, p1, bg);
        dl->AddText(ImVec2(top.x + pad, top.y + pad), sternbild::col::warning, message.c_str());
        keep_clear.push_back({top.x, top.y, p1.x, p1.y});
    }

    const ImU32 ink = look.text ? look.text : sternbild::col::parchment;
    const ImU32 shade = sternbild::col::shade(160);

    if (opts.scale_bar.value_or(false)) {
        if (const caliper_scene::ScaleBar bar = view.scale_bar(size.x, size.y); bar.visible) {
            const float len = static_cast<float>(bar.pixels);
            const float m = 12.0f;
            const ImVec2 a(p0.x + m, p1.y - m);
            const ImVec2 b(p0.x + m + len, p1.y - m);
            dl->AddLine(a, b, ink, 2.0f);
            dl->AddLine(a, ImVec2(a.x, a.y - 5.0f), ink, 2.0f);
            dl->AddLine(b, ImVec2(b.x, b.y - 5.0f), ink, 2.0f);
            const ImVec2 at(a.x, a.y - 6.0f - ImGui::GetTextLineHeight());
            dl->AddText(at, ink, bar.label.c_str());
            const float label_w = ImGui::CalcTextSize(bar.label.c_str()).x;
            keep_clear.push_back({a.x - 2.0f, at.y - 2.0f, std::max(b.x, at.x + label_w) + 2.0f, a.y + 2.0f});
        }
    }

    if (opts.axes.value_or(false)) {
        const caliper_host::LabelRect mark = draw_viewport_axes_mark(dl, view, p1);
        if (mark.x1 > mark.x0)
            keep_clear.push_back(mark);
    }

    if (opts.labels.value_or(true) && view.width() > 0 && view.height() > 0) {
        std::vector<caliper_scene::LabelAnchor> labels;
        std::vector<caliper_scene::LabelAnchor> items;
        std::vector<bool> annotations;
        std::vector<bool> rings;

        for (caliper_scene::LabelAnchor& a : view.labels()) {
            const std::string& path = view.tree().path(a.entity);
            if (path.rfind("blueprint-overlay/", 0) != 0) {
                items.push_back(std::move(a));
                continue;
            }
            rings.push_back(path.rfind("blueprint-overlay/marker/", 0) == 0);
            labels.push_back(std::move(a));
        }

        std::vector<int> priorities;
        for (std::size_t i = 0; i < labels.size(); ++i)
            priorities.push_back(static_cast<int>(i));

#if defined(CALIPER_HAVE_DRAW)
        struct RankedLabel {
            float priority = 0.0f;
            caliper_scene::LabelAnchor anchor;
        };
        std::vector<RankedLabel> prog_labels;
        const caliper_scene::Mat4 identity;
        for (const caliper_draw::DrawRuntime* rt : view.draw_runtimes()) {
            const bool clip_space = rt->camera() == caliper_builder::blueprint::CameraMode::none;
            const caliper_scene::Mat4& clip = clip_space ? identity : view.program_clip();
            for (caliper_draw::Label& l : rt->labels(nullptr)) {
                double hp[4] = {};
                caliper_scene::transform_h(clip, {l.position[0], l.position[1], l.position[2]}, hp);
                if (!(hp[3] > 0.0))
                    continue;
                const double nx = hp[0] / hp[3];
                const double ny = hp[1] / hp[3];
                if (!std::isfinite(nx) || !std::isfinite(ny) || std::fabs(nx) > 1.0 || std::fabs(ny) > 1.0)
                    continue;
                caliper_scene::LabelAnchor a;
                a.x = static_cast<float>((nx + 1.0) * 0.5 * view.width());
                a.y = static_cast<float>((1.0 - ny) * 0.5 * view.height());
                a.depth = static_cast<float>(hp[3]);
                a.text = std::move(l.text);
                a.pin = static_cast<std::uint8_t>(l.align);
                prog_labels.push_back({l.priority, std::move(a)});
            }
        }
        std::stable_sort(prog_labels.begin(), prog_labels.end(), [](const RankedLabel& a, const RankedLabel& b) {
            return a.priority > b.priority;
        });
        for (std::size_t i = 0; i < prog_labels.size() && i < caliper_host::kMaxLabels; ++i) {
            priorities.push_back(static_cast<int>(caliper_host::kMaxLabels + labels.size()));
            labels.push_back(std::move(prog_labels[i].anchor));
        }
#endif

        annotations.assign(rings.size(), true);
        for (caliper_scene::LabelAnchor& a : items) {
            priorities.push_back(static_cast<int>(2 * caliper_host::kMaxLabels + labels.size()));
            labels.push_back(std::move(a));
        }
        annotations.resize(labels.size(), false);
        rings.resize(labels.size(), false);

        SceneOverlayInput ov;
        ov.positions = positions;
        ov.annotations = &annotations;
        ov.rings = &rings;
        ov.priorities = &priorities;
        ov.accent = look.accent ? look.accent : sternbild::col::bronze;
        ov.draw = dl;
        ov.origin = p0;
        ov.scale_x = size.x / static_cast<float>(view.width());
        ov.scale_y = size.y / static_cast<float>(view.height());
        ov.labels = &labels;
        ov.ink = ink;
        ov.shade = shade;
        ov.keep_clear = &keep_clear;
        draw_scene_overlays(ov);
    } else if (positions) positions->clear();
}

}  // namespace caliper_live_views
