// The panel renderer draws from resolved data and returns the image as PNG.
#include "runtime/blueprint_runtime/blueprint_offscreen.h"

#include "core/command_keys.gen.h"
#include "core/source_gate.h"
#include "core/stores/export_service.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "runtime/blueprint_runtime/blueprint_check.h"
#include "runtime/blueprint_runtime/blueprint_live_host.h"
#include "runtime/blueprint_runtime/blueprint_offscreen_canvas.h"
#include "runtime/blueprint_runtime/blueprint_probe_data.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <utility>

namespace caliper_host {

namespace cmd = caliper_builder::cmd;

namespace blueprint = caliper_builder::blueprint;

OffscreenPanelRenderer::OffscreenPanelRenderer(BlueprintOffscreen* canvas, float text_scale, PrepareLimits limits)
    : shared_(canvas), text_scale_(text_scale), limits_(limits) {}

OffscreenPanelRenderer::~OffscreenPanelRenderer() = default;

PanelPng OffscreenPanelRenderer::render_panel(const blueprint::Blueprint& s, const caliper_builder::PanelData& data, int width,
                                              int height) {
    PanelPng out;
    const blueprint::Panel* panel = s.find_panel(data.panel);
    if (!panel) {
        out.error = "The blueprint has no panel " + data.panel + ".";
        return out;
    }
    std::string why;
    if (!shared_ && !own_) own_ = BlueprintOffscreen::create(width, height, text_scale_, &why);
    BlueprintOffscreen* const canvas_ = shared_ ? shared_ : own_.get();
    if (!canvas_) {
        out.error = "The panel cannot be drawn off screen: " + why + ".";
        return out;
    }
    if (!canvas_->resize(width, height)) {
        out.error = "The size " + std::to_string(width) + "x" + std::to_string(height) + " cannot be drawn.";
        return out;
    }
    BlueprintColorKey key;
    key.reset(s);
    BlueprintPanelView view;
    view.data = prepare_panel(s, *panel, data, limits_);
    view.source_gate = caliper::source_gate(data.sources);
    view.key = &key;
    // The annotations, the cursor line and the bound texts, as the page draws them.
    BlueprintLiveHost host;
    host.values = values_;
    host.history = history_;
    host.blueprint = &s;
    host.sources = sources_;
    view.blueprint_panel = panel;
    view.instruments = &host;
    std::unique_ptr<OffscreenUiSession> ui_session;
    if (panel->primitive == blueprint::Primitive::ui) {
        ui_session = std::make_unique<OffscreenUiSession>(
            s, panel->id, view.data.ui, values_, history_, canvas_->scene_layer(), workspace_);
        view.ui = [&ui_session](const ImRect& content, const BlueprintLook& look) {
            return ui_session->draw(content, look);
        };
    }
    std::vector<uint8_t> rgba;
    const bool drawn = canvas_->render(
        3,
        [&](const ImRect& area) {
            const BlueprintPanelFrame f = draw_blueprint_panel(view, area, canvas_->look(), canvas_->textures());
            if (view.source_gate.complete()) draw_panel_overlays(*panel, f.content, canvas_->look(), host);
        },
        &rgba, &why);
    canvas_->with_context([&] {
        view.ui = nullptr;
        ui_session.reset();
        canvas_->textures().release(view.texture);
    });
    if (!drawn) {
        out.error = "The panel could not be drawn: " + why + ".";
        return out;
    }
    if (!export_encode_png(rgba.data(), (uint32_t)width, (uint32_t)height, &out.png)) {
        out.error = "The panel's image could not be encoded as PNG.";
        return out;
    }
    out.width = width;
    out.height = height;
    return out;
}

caliper_builder::CommandOutput panel_render_output(const PanelPng& png) {
    if (!png.ok())
        return caliper_builder::CommandOutput::fail(caliper_builder::Error(caliper_codes::kPanelRenderFailed, png.error));
    return caliper_builder::CommandOutput::ok({{cmd::Png::kPngBase64, blueprint_base64(png.png)},
                                               {cmd::Png::kWidth, png.width},
                                               {cmd::Png::kHeight, png.height}});
}

BlueprintCheckResult OffscreenPanelRenderer::check_blueprint(
    const blueprint::Blueprint& s, const std::vector<caliper_builder::PanelData>& panel_data,
    int width, int height, const caliper_builder::BlueprintCheckOptions& options) {
    auto run = [&](int w, int h, std::string_view fixture) {
        auto local = options;
        local.sizes.clear();
        local.check_bad_data = false;
        if (local.replay_values) local.replay_values = options.replay_values->clone();
        if (local.replay_history) local.replay_history = options.replay_history->clone();
        std::vector<caliper_builder::PanelData> data = panel_data;
        if (fixture != "live") {
            for (auto& pd : data) pd = probe_data(std::move(pd), fixture);
            // Probes test defined fallback states. Replay uses real data only.
            local.gestures.clear();
        }
        auto result = check_blueprint_once(s, data, w, h, local);
        result.set_fixture(fixture, w, h);
        return result;
    };
    const auto primary = run(width, height, "live");
    auto out = primary;
    if (!out.ok()) return out;
    std::vector<std::pair<int, int>> sizes = options.sizes;
    if (sizes.empty() && options.check_bad_data) sizes.emplace_back(width, height);
    for (const auto& [w, h] : sizes) {
        std::vector<std::string_view> fixtures{"live"};
        if (options.check_bad_data) fixtures.insert(fixtures.end(), {"empty", "nan", "constant", "oversized"});
        for (auto fixture : fixtures) {
            if (fixture == "live" && w == primary.width && h == primary.height) {
                out.include_primary(primary);
                continue;
            }
            out.merge(run(w, h, fixture), w, h);
            if (!out.ok()) return out;
        }
    }
    return out;
}

BlueprintCheckResult OffscreenPanelRenderer::check_blueprint_once(
    const blueprint::Blueprint& s,
    const std::vector<caliper_builder::PanelData>& panel_data,
    int width,
    int height,
    const caliper_builder::BlueprintCheckOptions& options) {
    BlueprintCheckResult out;
    const int target_w = std::clamp(width, 320, 4096);
    const int target_h = std::clamp(height, 240, 4096);
    if (s.panels.empty() && s.controls.empty()) return out;

    std::string why;
    if (!shared_ && !own_) own_ = BlueprintOffscreen::create(target_w, target_h, text_scale_, &why);
    BlueprintOffscreen* const canvas_ = shared_ ? shared_ : own_.get();
    if (!canvas_) {
        out.fail("The blueprint cannot be checked off screen: " + why + ".");
        return out;
    }
    const auto open_scene_layer = canvas_->scene_layer();

    BlueprintCheck check(s, target_w, target_h, canvas_->look());
    BlueprintLiveHost live_host;
    live_host.values = values_;
    live_host.history = history_;
    live_host.blueprint = &s;
    live_host.sources = sources_;
    return check.run(*canvas_, live_host, panel_data, options, open_scene_layer, workspace_, limits_, why);
}

std::string blueprint_base64(const std::string& bytes) {
    static const char* const k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 3 <= bytes.size(); i += 3) {
        const uint32_t v = (uint32_t)(uint8_t)bytes[i] << 16 | (uint32_t)(uint8_t)bytes[i + 1] << 8 | (uint8_t)bytes[i + 2];
        out += k[v >> 18];
        out += k[(v >> 12) & 63];
        out += k[(v >> 6) & 63];
        out += k[v & 63];
    }
    if (i + 1 == bytes.size()) {
        const uint32_t v = (uint32_t)(uint8_t)bytes[i] << 16;
        out += k[v >> 18];
        out += k[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == bytes.size()) {
        const uint32_t v = (uint32_t)(uint8_t)bytes[i] << 16 | (uint32_t)(uint8_t)bytes[i + 1] << 8;
        out += k[v >> 18];
        out += k[(v >> 12) & 63];
        out += k[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

}  // namespace caliper_host
