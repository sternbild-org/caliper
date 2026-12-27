// blueprint_offscreen.cpp: a blueprint or one panel drawn into an offscreen canvas
// (blueprint_offscreen.h).
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "core/command_keys.gen.h"
#include "runtime/blueprint_runtime/blueprint_check.h"
#include "runtime/blueprint_runtime/blueprint_probe_data.h"
#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "runtime/blueprint_runtime/blueprint_live_host.h"
#include "runtime/blueprint_runtime/component_kit.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/embed/core_lifecycle.h"
#include "core/stores/export_service.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/ui_scene_host.h"
#include "runtime/renderer/host_renderer.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <core/source_gate.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>

#include <algorithm>
#include <cmath>

namespace caliper_host {

namespace cmd = caliper_builder::cmd;

namespace blueprint = caliper_builder::blueprint;

namespace {
// The canvas whose atlas sternbild::fonts() points into, when one loaded the
// house faces itself.
thread_local BlueprintOffscreen* g_font_owner = nullptr;
}  // namespace

// The caller's contexts, put back on destruction.
struct BlueprintOffscreen::Saved {
    ImGuiContext* imgui = ImGui::GetCurrentContext();
    ImPlotContext* implot = ImPlot::GetCurrentContext();
    ImPlot3DContext* implot3d = ImPlot3D::GetCurrentContext();
    ~Saved() {
        ImGui::SetCurrentContext(imgui);
        ImPlot::SetCurrentContext(implot);
        ImPlot3D::SetCurrentContext(implot3d);
    }
};

struct BlueprintOffscreen::SceneHostHolder {
    std::unique_ptr<caliper_gfx::Backend> gfx;
    caliper_live_views::UiSceneHost host;
    ~SceneHostHolder() {
        host.reset();
        gfx.reset();
    }
};

std::unique_ptr<BlueprintOffscreen> BlueprintOffscreen::create(int width, int height, float text_scale, std::string* why) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        if (why) *why = "the canvas size " + std::to_string(width) + "x" + std::to_string(height) + " is out of range";
        return nullptr;
    }
    Saved saved;
    if (!saved.imgui && g_font_owner) {
        if (why) *why = "another offscreen canvas holds the house faces; draw with that one";
        return nullptr;
    }
    std::unique_ptr<BlueprintOffscreen> c(new BlueprintOffscreen());
    c->w_ = width;
    c->h_ = height;
    // A shared atlas when another context is current: the house faces of
    // sternbild::fonts() live in it.
    ImFontAtlas* shared = saved.imgui ? ImGui::GetIO().Fonts : nullptr;
    c->imgui_ = ImGui::CreateContext(shared);
    ImGui::SetCurrentContext(c->imgui_);
    c->implot_ = ImPlot::CreateContext();
    ImPlot::SetCurrentContext(c->implot_);
    c->implot3d_ = ImPlot3D::CreateContext();
    ImPlot3D::SetCurrentContext(c->implot3d_);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.AddFocusEvent(true);
    if (!shared) {
        sternbild::FontPaths fonts = sternbild::default_font_paths();
        fonts.display_font.clear();   // the wordmark's face; a blueprint has no wordmark
        sternbild::load_fonts(fonts);
        c->owns_fonts_ = true;
        g_font_owner = c.get();
    } else if (sternbild::fonts().ui) {
        io.FontDefault = sternbild::fonts().ui;
    }
    sternbild::apply_style();
    c->look_ = house_blueprint_look(text_scale);

    // Use the same renderer selection and startup diagnostics as `caliper shot`.
    std::string refusal;
    c->renderer_ = core_select_renderer(&refusal);
    if (!c->renderer_) {
        if (why) *why = refusal;
        return nullptr;
    }
    if (!c->renderer_->canvas_init(nullptr, HostRenderer::CANVAS_OFFSCREEN, width, height)) {
        if (why)
            *why = renderer_start_refusal(c->renderer_->name(), c->renderer_->start_error()) + " (a " +
                   std::to_string(width) + "x" + std::to_string(height) + " canvas)";
        return nullptr;
    }
    c->canvas_ = true;
    c->textures_ = std::make_unique<BlueprintTextures>();
    c->scene_holder_ = std::make_unique<SceneHostHolder>();
    SceneHostHolder* holder = c->scene_holder_.get();
    auto opener = [layer = c->scene_layer()](
                      std::unique_ptr<caliper_gfx::Backend>* owned, caliper_gfx::Backend** out_gfx,
                      const caliper_gfx::ProgramDesc** out_programs) {
        return layer && owned && out_gfx && out_programs && layer(owned, out_gfx, out_programs, nullptr);
    };
    holder->host.set_backend_opener(
        [holder, opener](caliper_gfx::Backend** out_gfx, const caliper_gfx::ProgramDesc** out_programs) {
            return opener(&holder->gfx, out_gfx, out_programs);
        });
    set_component_scene_provider(&holder->host);
    set_component_backend_opener(opener);
    return c;
}

BlueprintOffscreen::~BlueprintOffscreen() {
    if (g_font_owner == this) g_font_owner = nullptr;
    if (!imgui_) return;
    Saved saved;
    ImGui::SetCurrentContext(imgui_);
    ImPlot::SetCurrentContext(implot_);
    ImPlot3D::SetCurrentContext(implot3d_);
    // Detach and release offscreen scene host before destroying renderer / contexts.
    set_component_scene_provider(nullptr);
    set_component_backend_opener({});
    scene_holder_.reset();
    // In `caliper shot`'s order: the canvas (its ImGui backend destroys the
    // textures it made), then the textures' records, then the contexts.
    if (canvas_) renderer_->canvas_shutdown();
    textures_.reset();
    renderer_.reset();
    if (implot3d_) ImPlot3D::DestroyContext(implot3d_);
    if (implot_) ImPlot::DestroyContext(implot_);
    if (owns_fonts_) sternbild::release_fonts();
    ImGui::DestroyContext(imgui_);
    // A context of the caller's that was current is put back by `saved`;
    // ours must not be.
    if (saved.imgui == imgui_) saved.imgui = nullptr;
    if (saved.implot == implot_) saved.implot = nullptr;
    if (saved.implot3d == implot3d_) saved.implot3d = nullptr;
}

const char* BlueprintOffscreen::renderer_name() const { return renderer_ ? renderer_->name() : ""; }

void* BlueprintOffscreen::native_device() const { return renderer_ ? renderer_->native_device() : nullptr; }

void* BlueprintOffscreen::native_queue() const { return renderer_ ? renderer_->native_queue() : nullptr; }

BlueprintRuntime::SceneLayer BlueprintOffscreen::scene_layer() const {
    if (!renderer_ || !renderer_->scene_programs()) return {};
    return [renderer = renderer_.get()](std::unique_ptr<caliper_gfx::Backend>* owned, caliper_gfx::Backend** gfx,
                                       const caliper_gfx::ProgramDesc** programs, std::string* why) {
        *programs = renderer->scene_programs();
        *gfx = renderer->scene_backend(owned);
        if (*gfx && *programs) return true;
        if (why) *why = "no graphics backend for the scene";
        return false;
    };
}

bool BlueprintOffscreen::resize(int width, int height) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384 || !canvas_) return false;
    if (width == w_ && height == h_) return true;
    Saved saved;
    ImGui::SetCurrentContext(imgui_);
    renderer_->canvas_resize(width, height);
    w_ = width;
    h_ = height;
    return true;
}

void BlueprintOffscreen::with_context(const std::function<void()>& fn) {
    Saved saved;
    ImGui::SetCurrentContext(imgui_);
    ImPlot::SetCurrentContext(implot_);
    ImPlot3D::SetCurrentContext(implot3d_);
    fn();
}

bool BlueprintOffscreen::render_step(float dt, const std::function<void(ImGuiIO&)>& input,
                                     const std::function<void(const ImRect&)>& draw, std::vector<uint8_t>* rgba,
                                     std::string* why) {
    if (!canvas_) {
        if (why) *why = "no canvas";
        return false;
    }
    Saved saved;
    ImGui::SetCurrentContext(imgui_);
    ImPlot::SetCurrentContext(implot_);
    ImPlot3D::SetCurrentContext(implot3d_);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)w_, (float)h_);
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = std::clamp(std::isfinite(dt) ? dt : (1.0f / 60.0f), 0.001f, 1.0f);
    if (input) input(io);
    textures_->collect();
    renderer_->canvas_new_frame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##blueprint.canvas", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    draw(ImRect(ImVec2(0, 0), io.DisplaySize));
    ImGui::End();
    renderer_->canvas_render();
    if (rgba) {
        rgba->assign((size_t)w_ * (size_t)h_ * 4, 0);
        if (!renderer_->canvas_read_pixels(rgba->data(), w_ * 4)) {
            if (why) *why = std::string("could not read the frame back from the ") + renderer_->name() + " renderer";
            return false;
        }
        for (size_t i = 3; i < rgba->size(); i += 4) (*rgba)[i] = 255;
    }
    return true;
}

bool BlueprintOffscreen::render(int frames, const std::function<void(const ImRect&)>& draw, std::vector<uint8_t>* rgba,
                                std::string* why) {
    const int n = std::max(1, frames);
    for (int f = 0; f < n; ++f) {
        if (!render_step(1.0f / 60.0f, nullptr, draw, (f + 1 == n) ? rgba : nullptr, why)) return false;
    }
    return true;
}

// ---- panel.render ---------------------------------------------------------------------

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
