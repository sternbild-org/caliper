// The offscreen canvas owns its UI contexts, textures and renderer.
#include "runtime/blueprint_runtime/blueprint_offscreen_canvas.h"

#include "runtime/blueprint_runtime/component_kit.h"
#include "runtime/embed/core_lifecycle.h"
#include "runtime/draw/scene_compiler.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/ui_scene_host.h"
#include "runtime/renderer/host_renderer.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>

#include <algorithm>
#include <cmath>

namespace caliper_host {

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
    if (!saved.imgui && font_owner_) {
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
        font_owner_ = c.get();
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
    if (font_owner_ == this) font_owner_ = nullptr;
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
    // A preparation draw is never a sample or a capture.
    if (caliper_draw::SceneCheck::pending()) return false;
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

}  // namespace caliper_host
