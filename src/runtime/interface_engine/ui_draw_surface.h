// The draw surface owns the vector commands, input and hit of an open canvas, plot or scene.
// The piece thread borrows the draw list until close. The backend owns the layout.
// An intervening widget closes a canvas and preserves its hit until the script calls finish.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_vector.h"

#include <imgui.h>

#include <cstddef>
#include <string>

namespace caliper_ui {

class ImGuiCanvas;

// Only VectorSurface binds the thread. A hit query can precede the first draw on another thread.
class UiDrawSurface : private VectorSurface {
public:
    enum class Kind { None, Canvas, Plot, Scene };

    void prepare(UiCanvasInput input, bool legacy);
    VectorPointerScreen pointer(ImVec2 rmin) const;
    void open(Kind kind, ImDrawList* list, ImVec2 clip_min, ImVec2 clip_max,
              ImVec2 origin, const VectorPointerScreen& pointer);
    void finish_overlay(Kind kind);
    void abort_scene();
    void finish_open_canvas_for_imgui();
    std::string canvas_finish(ImGuiCanvas& canvas);
    void canvas_unwind(ImGuiCanvas& canvas);
    std::string canvas_hit() const;
    bool require_active_vector_surface(std::string* error_out) const;
    bool use_legacy_canvas_path(bool has_opts) const;
    bool consume_vector_error(std::string* error_out);
    std::size_t frame_bytes() const;
    static void restore_window_clip_rect();

    Kind kind() const { return kind_; }
    bool legacy() const { return legacy_; }
    UiCanvasInput input() const { return input_; }

    using VectorSurface::active;
    using VectorSurface::arc_to;
    using VectorSurface::begin_path;
    using VectorSurface::bezier_cubic;
    using VectorSurface::bezier_quad;
    using VectorSurface::circle_filled;
    using VectorSurface::circle_stroked;
    using VectorSurface::clear_error;
    using VectorSurface::close_path;
    using VectorSurface::cubic_to;
    using VectorSurface::current_transform;
    using VectorSurface::draw_list;
    using VectorSurface::draw_text;
    using VectorSurface::ellipse_filled;
    using VectorSurface::ellipse_stroked;
    using VectorSurface::emit_highlight_last;
    using VectorSurface::fill;
    using VectorSurface::flush;
    using VectorSurface::has_error;
    using VectorSurface::last_error;
    using VectorSurface::line;
    using VectorSurface::line_to;
    using VectorSurface::local_pointer;
    using VectorSurface::measure_text;
    using VectorSurface::move_to;
    using VectorSurface::polygon_filled;
    using VectorSurface::polyline_stroked;
    using VectorSurface::pop_transform;
    using VectorSurface::push_transform;
    using VectorSurface::quad_to;
    using VectorSurface::rect_filled;
    using VectorSurface::rect_stroked;
    using VectorSurface::reset_transform;
    using VectorSurface::rotate;
    using VectorSurface::rounded_rect_filled;
    using VectorSurface::rounded_rect_stroked;
    using VectorSurface::scale;
    using VectorSurface::stroke;
    using VectorSurface::to_local;
    using VectorSurface::to_screen;
    using VectorSurface::translate;

private:
    Kind kind_ = Kind::None;
    bool legacy_ = false;
    bool interrupted_ = false;
    std::string saved_hit_;
    UiCanvasInput input_{};
};

}  // namespace caliper_ui
