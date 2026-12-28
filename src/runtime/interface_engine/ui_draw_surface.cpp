// A canvas can finish before its caller reads its hit. A plot or scene closes its own overlay.
#include "runtime/interface_engine/ui_draw_surface.h"

#include "runtime/interface_engine/ui_affine.h"
#include "runtime/interface_engine/ui_imgui_canvas.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>
#include <string>
#include <utility>

namespace caliper_ui {

void UiDrawSurface::restore_window_clip_rect() {
    ImGuiContext* g = ImGui::GetCurrentContext();
    if (!g || !g->CurrentWindow)
        return;
    ImGuiWindow* win = g->CurrentWindow;
    if (win->DrawList && !win->DrawList->_ClipRectStack.empty())
        win->ClipRect = win->DrawList->_ClipRectStack.back();
}

void UiDrawSurface::prepare(UiCanvasInput input, bool legacy) {
    input_ = std::move(input);
    legacy_ = legacy;
    interrupted_ = false;
    saved_hit_.clear();
}

VectorPointerScreen UiDrawSurface::pointer(ImVec2 rmin) const {
    const UiCanvasInput& inp = input_;
    const ImGuiIO& io = ImGui::GetIO();
    const bool valid_mouse = ImGui::IsMousePosValid(&io.MousePos);

    VectorPointerScreen ptr;
    ptr.hovered = inp.hovered;
    ptr.active = inp.active;
    if (valid_mouse) {
        ptr.screen_pos = io.MousePos;
        ptr.screen_delta = ImVec2(inp.dx, inp.dy);
        ptr.screen_press_origin = ImVec2(rmin.x + inp.origin_x, rmin.y + inp.origin_y);
    } else {
        ptr.screen_pos = rmin;
        ptr.screen_delta = ImVec2(0.0f, 0.0f);
        ptr.screen_press_origin = rmin;
    }
    ptr.down = inp.down.left;
    ptr.pressed = inp.pressed.left;
    ptr.released = inp.released.left;
    ptr.clicked = inp.clicked.left;
    ptr.double_clicked = inp.double_clicked.left;
    ptr.hit_enabled = valid_mouse && (inp.hovered || inp.active);
    return ptr;
}

void UiDrawSurface::open(Kind kind, ImDrawList* list, ImVec2 clip_min, ImVec2 clip_max,
                         ImVec2 origin, const VectorPointerScreen& pointer) {
    begin(list, clip_min, clip_max, origin, pointer);
    kind_ = kind;
}

void UiDrawSurface::finish_overlay(Kind kind) {
    if (kind_ == kind && active()) {
        saved_hit_ = finish();
        kind_ = Kind::None;
        restore_window_clip_rect();
    }
}

void UiDrawSurface::abort_scene() {
    if (kind_ == Kind::Scene && active()) {
        unwind();
        kind_ = Kind::None;
        restore_window_clip_rect();
    }
    saved_hit_.clear();
    interrupted_ = false;
}

std::size_t UiDrawSurface::frame_bytes() const {
    if (kind_ == Kind::None)
        return 0;
    return path_point_count() * sizeof(ImVec2) + transform_depth() * sizeof(Affine2D);
}

void UiDrawSurface::finish_open_canvas_for_imgui() {
    if (kind_ == Kind::Canvas && active()) {
        saved_hit_ = finish();
        restore_window_clip_rect();
        interrupted_ = true;
        kind_ = Kind::None;
    }
}

bool UiDrawSurface::require_active_vector_surface(std::string* error_out) const {
    if (active())
        return true;
    if (interrupted_) {
        if (error_out) {
            *error_out =
                "canvas surface was closed by an intervening UI call; call canvas.begin or canvas.reserve again";
        }
        return false;
    }
    if (error_out)
        *error_out = "canvas.begin or canvas.reserve must be called before drawing on canvas (or call inside plot.begin / scene.begin)";
    return false;
}

bool UiDrawSurface::use_legacy_canvas_path(bool has_opts) const {
    if (kind_ != Kind::Canvas)
        return false;
    if (!legacy_ || has_opts)
        return false;
    if (!active())
        return !interrupted_;
    if (transform_depth() != 0)
        return false;
    const Affine2D& m = current_transform();
    return m.a == 1.0f && m.b == 0.0f && m.c == 0.0f && m.d == 1.0f &&
           m.tx == 0.0f && m.ty == 0.0f;
}

bool UiDrawSurface::consume_vector_error(std::string* error_out) {
    if (!has_error())
        return true;
    if (error_out)
        *error_out = last_error();
    clear_error();
    return false;
}

std::string UiDrawSurface::canvas_finish(ImGuiCanvas& canvas) {
    std::string hit;
    if (active()) {
        hit = finish();
        restore_window_clip_rect();
    } else if (interrupted_) {
        hit = saved_hit_;
    }
    kind_ = Kind::None;
    saved_hit_.clear();
    interrupted_ = false;
    canvas.close();
    legacy_ = false;
    return hit;
}

void UiDrawSurface::canvas_unwind(ImGuiCanvas& canvas) {
    if (kind_ != Kind::None) {
        const bool had_surface = active();
        unwind();
        if (had_surface)
            restore_window_clip_rect();
        kind_ = Kind::None;
    }
    saved_hit_.clear();
    interrupted_ = false;
    canvas.close();
    legacy_ = false;
}

std::string UiDrawSurface::canvas_hit() const {
    if (active())
        return live_hit_id();
    if (interrupted_)
        return saved_hit_;
    return {};
}

}  // namespace caliper_ui
