#include "runtime/interface_engine/ui_clock.h"
// blueprint_offscreen.cpp: a blueprint or one panel drawn into an offscreen canvas
// (blueprint_offscreen.h).
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_replay.h"
#include "runtime/blueprint_runtime/blueprint_probe_data.h"
#include "runtime/blueprint_runtime/blueprint_source_diagnosis.h"
#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "runtime/blueprint_runtime/blueprint_entities.h"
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
#include "core/blueprint/frame_diagnostics.h"
#include "runtime/interface_engine/ui_vm.h"

#include <core/blueprint/control.h>
#include <core/source_gate.h>
#include <core/session/blueprint_edit.h>
#include <core/session/events.h>
#include <core/session/history.h>
#include <core/session/piece_commands.h>
#include <core/session/values.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace caliper_host {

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
    return caliper_builder::CommandOutput::ok(
        {{"png_base64", blueprint_base64(png.png)}, {"width", png.width}, {"height", png.height}});
}

namespace {

bool find_tab_choices_for_panel(const blueprint::LayoutNode& node,
                                const std::string& target_id,
                                const std::string& path,
                                BlueprintTabChoice& out,
                                int depth = 0) {
    if (depth > 64) return false;
    if (node.kind == blueprint::LayoutNode::Kind::panel) return node.panel == target_id;
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        const std::string cp = path.empty() ? std::to_string(i) : (path + "." + std::to_string(i));
        if (find_tab_choices_for_panel(node.children[i], target_id, cp, out, depth + 1)) {
            if (node.kind == blueprint::LayoutNode::Kind::tabs) out[path] = static_cast<int>(i);
            return true;
        }
    }
    return false;
}

bool content_area_is_blank(const std::vector<uint8_t>& rgba, int img_w, int img_h, const ImRect& content) {
    if (rgba.size() < static_cast<std::size_t>(img_w) * static_cast<std::size_t>(img_h) * 4u) return false;
    const int x0 = std::clamp(static_cast<int>(std::floor(content.Min.x)) + 1, 0, img_w);
    const int y0 = std::clamp(static_cast<int>(std::floor(content.Min.y)) + 1, 0, img_h);
    const int x1 = std::clamp(static_cast<int>(std::ceil(content.Max.x)) - 1, 0, img_w);
    const int y1 = std::clamp(static_cast<int>(std::ceil(content.Max.y)) - 1, 0, img_h);
    if (x1 - x0 < 2 || y1 - y0 < 2) return false;

    uint8_t min_r = 255, max_r = 0;
    uint8_t min_g = 255, max_g = 0;
    uint8_t min_b = 255, max_b = 0;
    for (int y = y0; y < y1; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(img_w) * 4u;
        for (int x = x0; x < x1; ++x) {
            const std::size_t idx = row + static_cast<std::size_t>(x) * 4u;
            const uint8_t r = rgba[idx + 0];
            const uint8_t g = rgba[idx + 1];
            const uint8_t b = rgba[idx + 2];
            if (r < min_r) min_r = r;
            if (r > max_r) max_r = r;
            if (g < min_g) min_g = g;
            if (g > max_g) max_g = g;
            if (b < min_b) min_b = b;
            if (b > max_b) max_b = b;
            if ((max_r - min_r) > 2 || (max_g - min_g) > 2 || (max_b - min_b) > 2) return false;
        }
    }
    return true;
}

}  // namespace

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

class BlueprintCheck {
public:
    struct PlacedRect {
        BlueprintRect rect;
        bool is_tab = false;
    };

    BlueprintCheck(const caliper_builder::blueprint::Blueprint& blueprint, int width, int height,
                   const BlueprintLook& look);
    PlacedRect panel_rect(const std::string& id) const;
    BlueprintCheckResult run(BlueprintOffscreen& canvas, BlueprintLiveHost& live_host,
                             const std::vector<caliper_builder::PanelData>& panel_data,
                             const caliper_builder::BlueprintCheckOptions& options,
                             const BlueprintRuntime::SceneLayer& open_scene_layer,
                             const std::string& workspace, const PrepareLimits& limits, std::string& why);

private:
    const caliper_builder::blueprint::Blueprint& s;
    int target_w;
    int target_h;
    std::map<std::string, PlacedRect> placed;
    std::map<std::string, BlueprintRect> placed_controls;
    std::map<std::string, double> panel_slow_frame_ms;
};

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

BlueprintCheck::BlueprintCheck(const blueprint::Blueprint& blueprint, int width, int height, const BlueprintLook& look)
    : s(blueprint), target_w(width), target_h(height) {
    if (const std::optional<blueprint::LayoutNode> root = caliper_builder::effective_layout(s)) {
        BlueprintLayoutMetrics metrics = BlueprintLayoutMetrics::for_text_scale(look.text_scale);
        metrics.control_height = [&look](const blueprint::Control& c) { return blueprint_control_height(c, look); };
        const BlueprintRect full{0.0f, 0.0f, static_cast<float>(target_w), static_cast<float>(target_h)};
        const BlueprintLayout base_layout = compute_blueprint_layout(*root, s, full, metrics);
        for (const auto& lp : base_layout.panels) {
            if (lp.control) placed_controls[lp.id] = lp.rect;
            else placed[lp.id] = PlacedRect{lp.rect, lp.tab};
        }
        for (const blueprint::Panel& panel : s.panels) {
            if (placed.count(panel.id)) continue;
            BlueprintTabChoice choice;
            if (find_tab_choices_for_panel(*root, panel.id, "", choice)) {
                const BlueprintLayout tab_layout = compute_blueprint_layout(*root, s, full, metrics, choice);
                if (const BlueprintLayoutPanel* lp = tab_layout.find(panel.id)) {
                    placed[panel.id] = PlacedRect{lp->rect, lp->tab};
                }
            }
        }
        for (const blueprint::Control& control : s.controls) {
            if (placed_controls.count(control.id)) continue;
            BlueprintTabChoice choice;
            if (find_tab_choices_for_panel(*root, control.id, "", choice)) {
                const BlueprintLayout tab_layout = compute_blueprint_layout(*root, s, full, metrics, choice);
                if (const BlueprintLayoutPanel* lp = tab_layout.find(control.id)) {
                    placed_controls[control.id] = lp->rect;
                }
            }
        }
    }
}

BlueprintCheck::PlacedRect BlueprintCheck::panel_rect(const std::string& id) const {
    if (const auto it = placed.find(id); it != placed.end()) return it->second;
    return {{0.0f, 0.0f, static_cast<float>(target_w), static_cast<float>(target_h)}, false};
}

BlueprintCheckResult BlueprintCheck::run(BlueprintOffscreen& canvas, BlueprintLiveHost& live_host,
                                         const std::vector<caliper_builder::PanelData>& panel_data,
                                         const caliper_builder::BlueprintCheckOptions& options,
                                         const BlueprintRuntime::SceneLayer& open_scene_layer,
                                         const std::string& workspace, const PrepareLimits& limits, std::string& why) {
    BlueprintCheckResult out;
    std::map<std::string, const caliper_builder::PanelData*> data_by_panel;
    for (const auto& pd : panel_data) data_by_panel[pd.panel] = &pd;

    BlueprintColorKey key;
    key.reset(s);

    for (const blueprint::Panel& panel : s.panels) {
        PanelCheckResult pr;
        pr.id = panel.id;
        pr.primitive = blueprint::to_string(panel.primitive);

        const auto [rect, is_tab] = panel_rect(panel.id);
        pr.width = std::clamp(static_cast<int>(std::lround(rect.w)), 64, 4096);
        pr.height = std::clamp(static_cast<int>(std::lround(rect.h)), 64, 4096);

        caliper_builder::PanelData empty_pd;
        empty_pd.panel = panel.id;
        empty_pd.primitive = panel.primitive;
        const auto pd_it = data_by_panel.find(panel.id);
        const caliper_builder::PanelData& pd = pd_it != data_by_panel.end() ? *pd_it->second : empty_pd;

        // Inspect resolved PanelData for missing/empty/NaN sources.
        if (pd.error) {
            const std::string& ec = pd.error.code;
            const bool is_missing_err = (ec == caliper_codes::kResolveUnknownSource ||
                                         ec == caliper_codes::kResolveUnknownColumn ||
                                         ec == caliper_codes::kResolveUnavailable ||
                                         ec == caliper_codes::kResolveWaiting);
            if (is_missing_err) {
                const std::string eval_src =
                    ec == caliper_codes::kResolveUnavailable ? eval_error_source(s, panel, pd.error) : std::string();
                if (!eval_src.empty()) {
                    push_unique_str(pr.empty_sources, eval_src);
                } else {
                    push_unique_str(pr.missing_sources, ec + ": " + pd.error.message);
                }
            } else {
                pr.runtime_error = ec + ": " + pd.error.message;
            }
        }
        std::set<std::string> resolved_slot_names;
        for (const auto& slot : pd.slots) {
            resolved_slot_names.insert(slot.slot);
            scan_slot_data(s, slot, pr.empty_sources, pr.nan_sources);
        }
        for (const auto& ent : pd.entities) {
            if (ent.error) {
                const std::string& ec = ent.error.code;
                if (ec == caliper_codes::kResolveUnknownSource || ec == caliper_codes::kResolveUnknownColumn ||
                    ec == caliper_codes::kResolveUnavailable || ec == caliper_codes::kResolveWaiting) {
                    const std::string eval_src =
                        ec == caliper_codes::kResolveUnavailable ? eval_error_source(s, panel, ent.error)
                                                                 : std::string();
                    if (!eval_src.empty()) {
                        push_unique_str(pr.empty_sources, eval_src);
                    } else {
                        push_unique_str(pr.missing_sources, ent.path + ": " + ec + ": " + ent.error.message);
                    }
                } else if (pr.runtime_error.empty()) {
                    pr.runtime_error = ent.path + ": " + ec + ": " + ent.error.message;
                }
            }
            for (const auto& slot : ent.slots) {
                scan_slot_data(s, slot, pr.empty_sources, pr.nan_sources);
            }
        }

        // For UI panels, verify declared bindings against resolved slots (resolve_panel
        // silently skips unavailable live:* bindings on UI panels via optional_unavailable).
        if (panel.primitive == blueprint::Primitive::ui) {
            for (const auto& [slot_name, sv] : panel.bind) {
                if (sv.bindings.empty()) continue;
                if (resolved_slot_names.count(slot_name)) continue;
                const std::string origin = slot_origin(s, panel, slot_name);
                if (is_eval_origin(origin)) {
                    push_unique_str(pr.empty_sources, origin);
                } else {
                    push_unique_str(pr.missing_sources, slot_name);
                }
            }
        }

        pr.source_gate = caliper::source_gate(pd.sources);
        pr.loading = !pr.source_gate.complete() && !pr.source_gate.unavailable;
        pr.empty_state = pr.source_gate.unavailable;
        pr.shown_step = pr.source_gate.complete() ? pr.source_gate.step : std::nullopt;
        std::vector<uint8_t> rgba;
        BlueprintPanelFrame last_frame;
        const bool handled_entities = open_scene_layer && panel.primitive == blueprint::Primitive::scene &&
                                      !panel.entities.empty() && pr.source_gate.complete();
        if (handled_entities) {
            std::unique_ptr<caliper_gfx::Backend> owned;
            caliper_gfx::Backend* gfx = nullptr;
            const caliper_gfx::ProgramDesc* programs = nullptr;
            if (!open_scene_layer(&owned, &gfx, &programs, &why)) {
                out.fail("The scene panel '" + panel.id + "' cannot be drawn off screen: " + why + ".");
                return out;
            }
            caliper_live_views::SceneView scene_view(*gfx, programs);
            if (!scene_view.init(&why)) {
                out.fail("The scene panel '" + panel.id + "' cannot be drawn off screen: " + why + ".");
                return out;
            }
            scene_view.set_box_fit(true);
            scene_view.set_starting(blueprint_starting_camera(panel));
            std::vector<std::string> drawn_paths;
            const EntityScene scene = build_entity_scene(panel, pd);
            apply_entity_scene(scene_view, scene, &drawn_paths);
            std::vector<std::string> marks;
            apply_annotation_marks(scene_view, scene, scene_annotation_marks(panel, live_host), &marks);
            double last_ms = 0.0;
            for (int f = 0; f < 3; ++f) {
                const auto t0 = caliper_ui::UiClock::now();
                if (!scene_view.render(static_cast<uint32_t>(pr.width), static_cast<uint32_t>(pr.height), 1.0f,
                                       0xff161616u, &why)) {
                    out.fail("The scene panel '" + panel.id + "' could not be drawn: " + why + ".");
                    return out;
                }
                const auto t1 = caliper_ui::UiClock::now();
                last_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            }
            if (!scene_view.read_pixels(&rgba, &why)) {
                out.fail("The scene panel '" + panel.id + "' could not be read back: " + why + ".");
                return out;
            }
            pr.frame_ms = last_ms;
            last_frame.content = ImRect(ImVec2(0.0f, 0.0f), ImVec2(static_cast<float>(pr.width), static_cast<float>(pr.height)));
        }

        if (!handled_entities) {
            if (!canvas.resize(pr.width, pr.height)) {
                out.fail("The panel '" + panel.id + "' size " + std::to_string(pr.width) + "x" +
                            std::to_string(pr.height) + " cannot be drawn.");
                return out;
            }

            BlueprintPanelView view;
            view.data = prepare_panel(s, panel, pd, limits);
            view.source_gate = caliper::source_gate(pd.sources);
            view.key = &key;
            view.show_title = !is_tab;
            view.blueprint_panel = &panel;
            view.instruments = &live_host;

            std::unique_ptr<OffscreenUiSession> ui_session;
            if (panel.primitive == blueprint::Primitive::ui) {
                ui_session = std::make_unique<OffscreenUiSession>(
                    s, panel.id, view.data.ui, live_host.values, live_host.history, open_scene_layer, workspace);
                view.ui = [&ui_session](const ImRect& content, const BlueprintLook& look) {
                    return ui_session->draw(content, look);
                };
            }

            double last_draw_ms = 0.0;
            int render_frame_idx = 0;
            std::size_t heap_after_warmup = 0;
            bool captured_warmup_heap = false;
            std::vector<std::size_t> heap_samples;
            auto merge_guard_usage = [](std::map<std::string, caliper_ui::UiGuardEntry>& dst,
                                        const std::map<std::string, caliper_ui::UiGuardEntry>& src) {
                for (const auto& [k, v] : src) {
                    auto it = dst.find(k);
                    if (it == dst.end() || v.used > it->second.used || v.ratio > it->second.ratio) {
                        dst[k] = v;
                    }
                }
            };
            std::optional<caliper_ui::UiPanelDrawOutput> comp_out;
            const bool drawn = canvas.render(
                caliper_ui::limits::kLintHeapSampleFrames * caliper_ui::limits::kLintHeapSamples,
                [&](const ImRect& area) {
                    clear_last_drawn_component_output();
                    const auto t0 = caliper_ui::UiClock::now();
                    last_frame = draw_blueprint_panel(view, area, canvas.look(), canvas.textures());
                    if (view.source_gate.complete())
                        draw_panel_overlays(panel, last_frame.content, canvas.look(), live_host);
                    const auto t1 = caliper_ui::UiClock::now();
                    last_draw_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
                    if (ui_session && ui_session->has_program()) {
                        const auto& output = ui_session->last_output();
                        if (output.partial_frame)
                            pr.lint.push_back(BlueprintCheckLint{caliper_codes::kBlueprintLintPartialFrame,
                                "Caliper cannot retain a complete view frame.", "panel." + panel.id, 0, 0});
                        merge_guard_usage(pr.guard_usage, output.guard_usage);
                        if ((render_frame_idx + 1) % caliper_ui::limits::kLintHeapSampleFrames == 0) {
                            const auto heap = ui_session->collect_garbage();
                            heap_samples.push_back(heap);
                            if (!captured_warmup_heap) heap_after_warmup = heap;
                            captured_warmup_heap = true;
                        }
                    }
                    comp_out = last_drawn_component_output();
                    if (comp_out) {
                        merge_guard_usage(pr.guard_usage, comp_out->guard_usage);
                        pr.peak_heap_bytes = std::max<std::uint64_t>(pr.peak_heap_bytes, comp_out->peak_memory_bytes);
                        if (auto* host = last_drawn_component_host()) {
                            if ((render_frame_idx + 1) % caliper_ui::limits::kLintHeapSampleFrames == 0) {
                                const auto heap = host->collect_garbage();
                                heap_samples.push_back(heap);
                                if (!captured_warmup_heap) heap_after_warmup = heap;
                                captured_warmup_heap = true;
                                pr.heap_growth_bytes = static_cast<std::int64_t>(heap) -
                                                       static_cast<std::int64_t>(heap_after_warmup);
                            }
                        }
                    }
                    ++render_frame_idx;
                },
                &rgba, &why);

            if (heap_samples.size() == caliper_ui::limits::kLintHeapSamples &&
                std::adjacent_find(heap_samples.begin(), heap_samples.end(), std::greater_equal<std::size_t>()) == heap_samples.end() &&
                heap_samples.back() - heap_samples.front() > caliper_ui::limits::kLintHeapDriftBytes) {
                pr.lint.push_back({caliper_codes::kPieceUiLintHeapGrowth,
                    "Post-GC heap increased at every checkpoint beyond the 2 KiB live-heap allowance.",
                    "panel." + panel.id, 0, 0});
            }
            caliper_ui::UiPanelDrawOutput ui_out;
            bool ui_has_program = false;
            if (ui_session) {
                ui_has_program = ui_session->has_program();
                ui_out = ui_session->last_output();
                pr.frame_ms_cap = ui_session->frame_ms_cap();
                if (ui_has_program) {
                    const std::size_t heap_after_settle = ui_session->collect_garbage();
                    pr.peak_heap_bytes = ui_session->peak_memory_bytes();
                    pr.heap_growth_bytes = captured_warmup_heap
                        ? (static_cast<std::int64_t>(heap_after_settle) - static_cast<std::int64_t>(heap_after_warmup))
                        : 0;
                    if (auto mit = pr.guard_usage.find("memory_bytes"); mit != pr.guard_usage.end()) {
                        mit->second.used = std::max<std::uint64_t>(mit->second.used, pr.peak_heap_bytes);
                        if (mit->second.limit > 0) {
                            mit->second.ratio =
                                static_cast<double>(mit->second.used) / static_cast<double>(mit->second.limit);
                        }
                    }
                }
            }

            canvas.with_context([&] {
                view.ui = nullptr;
                ui_session.reset();
                canvas.textures().release(view.texture);
            });

            if (!drawn) {
                out.fail("The panel '" + panel.id + "' could not be drawn: " + why + ".");
                return out;
            }

            if (panel.primitive == blueprint::Primitive::ui) {
                if (!ui_has_program) {
                    pr.blank_render = true;
                    pr.frame_ms = last_draw_ms;
                } else {
                    pr.frame_ms = ui_out.frame_ms > 0.0 ? ui_out.frame_ms : last_draw_ms;
                    pr.source_gate = ui_out.source_gate;
                    pr.loading = ui_out.loading;
                    pr.empty_state = ui_out.empty_state;
                    pr.partial_frame = ui_out.partial_frame;
                    pr.shown_step = ui_out.shown_step;
                    if (!ui_out.source_gate.missing.empty()) {
                        const auto origin = check_source_origin(s, ui_out.source_gate.missing);
                        if (is_eval_origin(origin)) push_unique_str(pr.empty_sources, origin);
                        else push_unique_str(pr.missing_sources, ui_out.source_gate.missing);
                    }
                    for (const auto& bs : pd.sources) {
                        if (bs.on_demand || bs.state == caliper::SourceState::ready) continue;
                        const std::string key = bs.source.empty() ? bs.slot : bs.source;
                        std::string origin = !bs.source.empty()
                            ? check_source_origin(s, binding_root_source(bs.source))
                            : std::string();
                        if (origin.empty() && !bs.slot.empty()) origin = slot_origin(s, panel, bs.slot);
                        if (is_eval_origin(origin)) push_unique_str(pr.empty_sources, origin);
                        else push_unique_str(pr.missing_sources, key);
                    }
                    if (!ui_out.error.ok() && pr.runtime_error.empty()) {
                        pr.runtime_error = ui_out.error.code + ": " + ui_out.error.message;
                    }
                    for (const std::string& slot_name : ui_out.missing_sources) {
                        const std::string origin = slot_origin(s, panel, slot_name);
                        if (is_eval_origin(origin)) {
                            push_unique_str(pr.empty_sources, origin);
                        } else {
                            push_unique_str(pr.missing_sources, slot_name);
                        }
                    }
                    for (const std::string& slot_name : ui_out.empty_sources) {
                        const std::string origin = slot_origin(s, panel, slot_name);
                        push_unique_str(pr.empty_sources, is_eval_origin(origin) ? origin : slot_name);
                    }
                    for (const std::string& ns : ui_out.nan_sources) push_unique_str(pr.nan_sources, ns);
                    for (const std::string& ct : ui_out.clipped_text) push_unique_str(pr.clipped_text, ct);
                    for (const std::string& ot : ui_out.overlapping_text) push_unique_str(pr.overlapping_text, ot);
                }
            } else if (comp_out) {
                const LibraryUiComponent* comp = find_library_ui_component(panel_component_name(panel.primitive));
                if (comp) pr.frame_ms_cap = comp->frame_ms;
                pr.frame_ms = comp_out->frame_ms > 0.0 ? comp_out->frame_ms : last_draw_ms;
                if (!comp_out->error.ok() && pr.runtime_error.empty()) {
                    pr.runtime_error = comp_out->error.code + ": " + comp_out->error.message;
                }
                for (const std::string& ct : comp_out->clipped_text) push_unique_str(pr.clipped_text, ct);
                for (const std::string& ot : comp_out->overlapping_text) push_unique_str(pr.overlapping_text, ot);
            } else {
                pr.frame_ms = last_draw_ms;
            }
        }

        if (!export_encode_png(rgba.data(), static_cast<uint32_t>(pr.width), static_cast<uint32_t>(pr.height),
                               &pr.png)) {
            out.fail("The panel '" + panel.id + "' image could not be encoded as PNG.");
            return out;
        }

        // A frame over its quality cap (16 ms or declared [ui].frame_ms) emits piece.ui_lint_slow_frame.
        // A slow frame is information only: no frame time refuses a panel.
        if (pr.runtime_error.empty()) {
            if (pr.frame_ms > pr.frame_ms_cap) {
                char lbuf[224];
                std::snprintf(
                    lbuf,
                    sizeof lbuf,
                    "Panel '%s' rendered in %.2f ms, exceeding its %.1f ms quality frame budget.",
                    panel.id.c_str(),
                    pr.frame_ms,
                    pr.frame_ms_cap);
                pr.lint.push_back(BlueprintCheckLint{
                    caliper_codes::kPieceUiLintSlowFrame,
                    lbuf,
                    "panel." + panel.id, 0, 0});
            }
        }

        // Check for blank render when no runtime error already explains the panel state.
        if (pr.runtime_error.empty() &&
            (pr.blank_render || content_area_is_blank(rgba, pr.width, pr.height, last_frame.content))) {
            pr.blank_render = true;
            pr.lint.push_back(BlueprintCheckLint{
                caliper_codes::kBlueprintLintEmptyRender,
                "Panel '" + panel.id + "' rendered a blank content area with no visible primitives or pixel contrast.",
                "panel." + panel.id, 0, 0});
        }
        const double frame_ms = pr.frame_ms;
        if (out.add_panel(std::move(pr))) panel_slow_frame_ms[panel.id] = frame_ms;
    }

    caliper_builder::ValueStore local_values;
    if (!live_host.values && !s.controls.empty()) local_values.reset(s);
    BlueprintLiveHost control_host = live_host;
    if (!control_host.values) control_host.values = &local_values;

    for (const blueprint::Control& control : s.controls) {
        ControlCheckResult cr;
        cr.id = control.id;
        cr.kind = blueprint::control_kind_name(control.kind);
        const LibraryUiComponent* comp = find_library_ui_component(control_component_name(control.kind));
        cr.frame_ms_cap = comp ? comp->frame_ms : 4.0;

        const float default_h = blueprint_control_height(control, canvas.look());
        BlueprintRect rect{0.0f, 0.0f, static_cast<float>(target_w), default_h};
        if (const auto it = placed_controls.find(control.id); it != placed_controls.end()) {
            rect = it->second;
        }
        cr.width = std::clamp(static_cast<int>(std::lround(rect.w)), 64, 4096);
        cr.height = std::clamp(static_cast<int>(std::lround(rect.h)), 16, 4096);

        if (!canvas.resize(cr.width, cr.height)) {
            out.fail("The control '" + control.id + "' size " + std::to_string(cr.width) + "x" +
                        std::to_string(cr.height) + " cannot be drawn.");
            return out;
        }

        std::vector<uint8_t> ctrl_rgba;
        std::optional<std::size_t> control_heap_baseline;
        std::size_t control_heap = 0;
        std::uint64_t control_peak_heap = 0;
        double last_draw_ms = 0.0;
        std::optional<caliper_ui::UiPanelDrawOutput> comp_out;
        const bool drawn = canvas.render(
            3,
            [&](const ImRect& area) {
                clear_last_drawn_component_output();
                const auto t0 = caliper_ui::UiClock::now();
                draw_blueprint_control(control, area, canvas.look(), control_host);
                const auto t1 = caliper_ui::UiClock::now();
                last_draw_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
                comp_out = last_drawn_component_output();
                if (comp_out) {
                    control_peak_heap = std::max<std::uint64_t>(control_peak_heap, comp_out->peak_memory_bytes);
                    out.record_control_guards(comp_out->guard_usage);
                    if (auto* host = last_drawn_component_host()) {
                        control_heap = host->collect_garbage();
                        if (!control_heap_baseline) control_heap_baseline = control_heap;
                    }
                }
            },
            &ctrl_rgba, &why);
        out.record_control_heap(control_peak_heap, control_heap, control_heap_baseline);
        if (!drawn) {
            out.fail("The control '" + control.id + "' could not be drawn: " + why + ".");
            return out;
        }

        if (comp_out) {
            cr.frame_ms = comp_out->frame_ms > 0.0 ? comp_out->frame_ms : last_draw_ms;
            if (!comp_out->error.ok()) {
                cr.runtime_error = comp_out->error.code + ": " + comp_out->error.message;
            }
            for (const std::string& ct : comp_out->clipped_text) push_unique_str(cr.clipped_text, ct);
            for (const std::string& ot : comp_out->overlapping_text) push_unique_str(cr.overlapping_text, ot);
        } else {
            cr.frame_ms = last_draw_ms;
        }

        if (cr.runtime_error.empty()) {
            if (cr.frame_ms > cr.frame_ms_cap) {
                char lbuf[224];
                std::snprintf(
                    lbuf,
                    sizeof lbuf,
                    "Control '%s' rendered in %.2f ms, exceeding its %.1f ms quality frame budget.",
                    control.id.c_str(),
                    cr.frame_ms,
                    cr.frame_ms_cap);
                cr.lint.push_back(BlueprintCheckLint{
                    caliper_codes::kPieceUiLintSlowFrame,
                    lbuf,
                    "control." + control.id, 0, 0});
            }
        }
        out.add_control(std::move(cr));
    }

    if (!options.gestures.empty()) {
        if (!canvas.resize(target_w, target_h)) {
            out.fail("The replay size " + std::to_string(target_w) + "x" + std::to_string(target_h) +
                        " cannot be drawn.");
            return out;
        }

        BlueprintReplay replay(s, live_host, options);
        auto observe_frame = [&](const std::string& id, double frame_ms, double cap) {
            double& worst_ms = panel_slow_frame_ms[id];
            if (frame_ms > worst_ms) {
                worst_ms = frame_ms;
                out.record_slow_frame(id, worst_ms, cap);
            }
        };
        replay.run(canvas, target_w, target_h, data_by_panel, workspace, open_scene_layer, observe_frame, out, why);
    }

    return out;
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
