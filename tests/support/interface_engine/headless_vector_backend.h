// The recording backend with a real vector surface and no window: a canvas has its transforms and its hit test.
#pragma once

#include "runtime/interface_engine/ui_vector.h"
#include "recording_backend.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui::test {

// Headless UiBackend backed by caliper_ui::VectorSurface with ImDrawList* == nullptr
// so pure UiVm tests exercise analytical hit-testing, affine transforms, local_pointer,
// and path/transform limits without creating a Dear ImGui context or window.
class HeadlessVectorBackend final : public RecordingBackend {
public:
    caliper_ui::UiCanvasInput next_input{};
    ImVec2 canvas_origin{100.0f, 50.0f};
    std::size_t last_triangles = 0;
    std::size_t last_primitives = 0;

    static caliper_ui::FillOptions to_fill(const caliper_ui::UiCanvasFillOptions& o) {
        caliper_ui::FillOptions out;
        out.rule = (o.rule == caliper_ui::UiCanvasFillRule::EvenOdd)
            ? caliper_ui::FillRule::EvenOdd
            : caliper_ui::FillRule::NonZero;
        out.id = o.id;
        out.hit_padding = o.hit_padding;
        return out;
    }

    static caliper_ui::StrokeOptions to_stroke(const caliper_ui::UiCanvasStrokeOptions& o) {
        caliper_ui::StrokeOptions out;
        switch (o.join) {
            case caliper_ui::UiCanvasLineJoin::Round: out.join = caliper_ui::LineJoin::Round; break;
            case caliper_ui::UiCanvasLineJoin::Bevel: out.join = caliper_ui::LineJoin::Bevel; break;
            case caliper_ui::UiCanvasLineJoin::Miter:
            default: out.join = caliper_ui::LineJoin::Miter; break;
        }
        switch (o.cap) {
            case caliper_ui::UiCanvasLineCap::Round: out.cap = caliper_ui::LineCap::Round; break;
            case caliper_ui::UiCanvasLineCap::Square: out.cap = caliper_ui::LineCap::Square; break;
            case caliper_ui::UiCanvasLineCap::Butt:
            default: out.cap = caliper_ui::LineCap::Butt; break;
        }
        out.miter_limit = o.miter_limit;
        out.screen_space_width = o.screen_space;
        out.id = o.id;
        out.hit_padding = o.hit_padding;
        return out;
    }

    static caliper_ui::TextOptions to_text(const caliper_ui::UiCanvasTextOptions& o) {
        caliper_ui::TextOptions out;
        out.font = nullptr;
        out.font_size = o.size > 0.0f ? o.size : (o.mono ? 13.0f : 15.0f);
        out.align_x = o.align_x;
        out.align_y = o.align_y;
        out.id = o.id;
        return out;
    }

    bool consume_err(std::string* err_out) {
        if (!surface_.has_error())
            return true;
        if (err_out)
            *err_out = surface_.last_error();
        surface_.clear_error();
        return false;
    }

    caliper_ui::VectorPointerScreen make_ptr() const {
        caliper_ui::VectorPointerScreen p;
        p.hovered = next_input.hovered;
        p.active = next_input.active;
        p.screen_pos = ImVec2(canvas_origin.x + next_input.x, canvas_origin.y + next_input.y);
        p.screen_delta = ImVec2(next_input.dx, next_input.dy);
        p.screen_press_origin = ImVec2(canvas_origin.x + next_input.origin_x, canvas_origin.y + next_input.origin_y);
        p.down = next_input.down.left;
        p.pressed = next_input.pressed.left;
        p.released = next_input.released.left;
        p.clicked = next_input.clicked.left;
        p.double_clicked = next_input.double_clicked.left;
        p.hit_enabled = next_input.hovered || next_input.active;
        return p;
    }

    caliper_ui::UiCanvasInput canvas_begin(std::string_view /*id*/, float w, float h) override {
        const ImVec2 clip_min = canvas_origin;
        const ImVec2 clip_max(canvas_origin.x + std::max(1.0f, w), canvas_origin.y + std::max(1.0f, h));
        surface_.begin(nullptr, clip_min, clip_max, canvas_origin, make_ptr());
        return next_input;
    }

    caliper_ui::UiCanvasRect canvas_reserve(std::string_view /*id*/, float w, float h) override {
        const float ew = std::max(1.0f, w);
        const float eh = std::max(1.0f, h);
        const ImVec2 clip_min = canvas_origin;
        const ImVec2 clip_max(canvas_origin.x + ew, canvas_origin.y + eh);
        surface_.begin(nullptr, clip_min, clip_max, ImVec2(0.0f, 0.0f), make_ptr());
        return caliper_ui::UiCanvasRect{canvas_origin.x, canvas_origin.y, ew, eh};
    }

    std::string canvas_finish() override {
        last_triangles = surface_.triangles_emitted();
        last_primitives = surface_.primitives_emitted();
        return surface_.finish();
    }

    void canvas_unwind() override { surface_.unwind(); }
    std::string canvas_hit() const override { return surface_.live_hit_id(); }
    caliper_ui::UiCanvasInput canvas_input() const override { return next_input; }

    caliper_ui::UiCanvasLocalPointer canvas_local_pointer() const override {
        const caliper_ui::VectorLocalPointer v = surface_.local_pointer();
        caliper_ui::UiCanvasLocalPointer o;
        o.hovered = v.hovered;
        o.active = v.active;
        o.x = v.x;
        o.y = v.y;
        o.dx = v.dx;
        o.dy = v.dy;
        o.origin_x = v.origin_x;
        o.origin_y = v.origin_y;
        o.drag_x = v.drag_x;
        o.drag_y = v.drag_y;
        o.down = v.down;
        o.pressed = v.pressed;
        o.dragging = v.dragging;
        o.released = v.released;
        o.clicked = v.clicked;
        o.double_clicked = v.double_clicked;
        return o;
    }

    bool canvas_push_transform(std::string* err) override {
        surface_.clear_error();
        return surface_.push_transform() ? true : consume_err(err);
    }
    bool canvas_pop_transform(std::string* err) override {
        surface_.clear_error();
        return surface_.pop_transform() ? true : consume_err(err);
    }
    void canvas_reset_transform() override { surface_.reset_transform(); }
    bool canvas_translate(float dx, float dy, std::string* err) override {
        surface_.clear_error();
        surface_.translate(dx, dy);
        return consume_err(err);
    }
    bool canvas_rotate(float r, std::string* err) override {
        surface_.clear_error();
        surface_.rotate(r);
        return consume_err(err);
    }
    bool canvas_scale(float sx, float sy, std::string* err) override {
        surface_.clear_error();
        surface_.scale(sx, sy);
        return consume_err(err);
    }
    std::pair<float, float> canvas_to_local(float sx, float sy) const override {
        const ImVec2 p = surface_.to_local(sx, sy);
        return {p.x, p.y};
    }
    std::pair<float, float> canvas_to_screen(float lx, float ly) const override {
        const ImVec2 p = surface_.to_screen(lx, ly);
        return {p.x, p.y};
    }

    void canvas_begin_path() override { surface_.begin_path(); }
    bool canvas_move_to(float x, float y, std::string* err) override {
        surface_.clear_error();
        return surface_.move_to(x, y) ? true : consume_err(err);
    }
    bool canvas_line_to(float x, float y, std::string* err) override {
        surface_.clear_error();
        return surface_.line_to(x, y) ? true : consume_err(err);
    }
    bool canvas_quad_to(float cx, float cy, float x, float y, std::string* err) override {
        surface_.clear_error();
        return surface_.quad_to(cx, cy, x, y) ? true : consume_err(err);
    }
    bool canvas_cubic_to(
        float c1x, float c1y, float c2x, float c2y, float x, float y, std::string* err) override {
        surface_.clear_error();
        return surface_.cubic_to(c1x, c1y, c2x, c2y, x, y) ? true : consume_err(err);
    }
    bool canvas_arc(
        float cx, float cy, float r, float a0, float a1, bool ccw, std::string* err) override {
        surface_.clear_error();
        return surface_.arc_to(cx, cy, r, a0, a1, ccw) ? true : consume_err(err);
    }
    void canvas_close_path() override { (void)surface_.close_path(); }
    bool canvas_fill(
        std::uint32_t col, const caliper_ui::UiCanvasFillOptions& opts, std::string* err) override {
        surface_.clear_error();
        (void)surface_.fill(col, to_fill(opts));
        return consume_err(err);
    }
    bool canvas_stroke(
        std::uint32_t col, float w, const caliper_ui::UiCanvasStrokeOptions& opts, std::string* err) override {
        surface_.clear_error();
        (void)surface_.stroke(col, w, to_stroke(opts));
        return consume_err(err);
    }
    bool canvas_polygon(
        const std::pair<float, float>* pts,
        std::size_t count,
        std::uint32_t col,
        const caliper_ui::UiCanvasFillOptions& opts,
        std::string* err) override {
        std::vector<ImVec2> v;
        v.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
            v.emplace_back(pts[i].first, pts[i].second);
        surface_.clear_error();
        (void)surface_.polygon_filled(v, col, to_fill(opts));
        return consume_err(err);
    }
    bool canvas_polyline_ex(
        const std::pair<float, float>* pts,
        std::size_t count,
        std::uint32_t col,
        bool closed,
        float w,
        const caliper_ui::UiCanvasStrokeOptions& opts,
        bool /*has_opts*/,
        std::string* err) override {
        std::vector<ImVec2> v;
        v.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
            v.emplace_back(pts[i].first, pts[i].second);
        surface_.clear_error();
        (void)surface_.polyline_stroked(v, closed, col, w, to_stroke(opts));
        return consume_err(err);
    }
    bool canvas_line_ex(
        float x1, float y1, float x2, float y2,
        std::uint32_t col, float w, const caliper_ui::UiCanvasStrokeOptions& opts,
        bool /*has_opts*/, std::string* err) override {
        surface_.clear_error();
        (void)surface_.line(x1, y1, x2, y2, col, w, to_stroke(opts));
        return consume_err(err);
    }
    bool canvas_bezier_cubic(
        float x0, float y0, float c1x, float c1y, float c2x, float c2y, float x3, float y3,
        std::uint32_t col, float w, const caliper_ui::UiCanvasStrokeOptions& opts, std::string* err) override {
        surface_.clear_error();
        (void)surface_.bezier_cubic(x0, y0, c1x, c1y, c2x, c2y, x3, y3, col, w, to_stroke(opts));
        return consume_err(err);
    }
    bool canvas_bezier_quad(
        float x0, float y0, float cx, float cy, float x2, float y2,
        std::uint32_t col, float w, const caliper_ui::UiCanvasStrokeOptions& opts, std::string* err) override {
        surface_.clear_error();
        (void)surface_.bezier_quad(x0, y0, cx, cy, x2, y2, col, w, to_stroke(opts));
        return consume_err(err);
    }
    bool canvas_rect_ex(
        float x, float y, float w, float h,
        std::uint32_t col, float thickness, const caliper_ui::UiCanvasStrokeOptions& opts,
        bool /*has_opts*/, std::string* err) override {
        surface_.clear_error();
        (void)surface_.rect_stroked(x, y, w, h, col, thickness, to_stroke(opts));
        return consume_err(err);
    }
    bool canvas_rect_filled_ex(
        float x, float y, float w, float h,
        std::uint32_t col, const caliper_ui::UiCanvasFillOptions& opts,
        bool /*has_opts*/, std::string* err) override {
        surface_.clear_error();
        (void)surface_.rect_filled(x, y, w, h, col, to_fill(opts));
        return consume_err(err);
    }
    bool canvas_rounded_rect(
        float x, float y, float w, float h, float r,
        std::uint32_t col, float thickness, const caliper_ui::UiCanvasStrokeOptions& opts, std::string* err) override {
        surface_.clear_error();
        (void)surface_.rounded_rect_stroked(x, y, w, h, r, col, thickness, to_stroke(opts));
        return consume_err(err);
    }
    bool canvas_rounded_rect_filled(
        float x, float y, float w, float h, float r,
        std::uint32_t col, const caliper_ui::UiCanvasFillOptions& opts, std::string* err) override {
        surface_.clear_error();
        (void)surface_.rounded_rect_filled(x, y, w, h, r, col, to_fill(opts));
        return consume_err(err);
    }
    bool canvas_circle_ex(
        float cx, float cy, float r,
        std::uint32_t col, float thickness, const caliper_ui::UiCanvasStrokeOptions& opts,
        bool /*has_opts*/, std::string* err) override {
        surface_.clear_error();
        (void)surface_.circle_stroked(cx, cy, r, col, thickness, to_stroke(opts));
        return consume_err(err);
    }
    bool canvas_circle_filled_ex(
        float cx, float cy, float r,
        std::uint32_t col, const caliper_ui::UiCanvasFillOptions& opts,
        bool /*has_opts*/, std::string* err) override {
        surface_.clear_error();
        (void)surface_.circle_filled(cx, cy, r, col, to_fill(opts));
        return consume_err(err);
    }
    bool canvas_ellipse(
        float cx, float cy, float rx, float ry,
        std::uint32_t col, float thickness, const caliper_ui::UiCanvasStrokeOptions& opts, std::string* err) override {
        surface_.clear_error();
        (void)surface_.ellipse_stroked(cx, cy, rx, ry, col, thickness, to_stroke(opts));
        return consume_err(err);
    }
    bool canvas_ellipse_filled(
        float cx, float cy, float rx, float ry,
        std::uint32_t col, const caliper_ui::UiCanvasFillOptions& opts, std::string* err) override {
        surface_.clear_error();
        (void)surface_.ellipse_filled(cx, cy, rx, ry, col, to_fill(opts));
        return consume_err(err);
    }
    bool canvas_text_ex(
        float x, float y, std::string_view text,
        std::uint32_t col, const caliper_ui::UiCanvasTextOptions& opts,
        bool /*has_table_opts*/, std::string* err) override {
        surface_.clear_error();
        (void)surface_.draw_text(x, y, text, col, to_text(opts));
        return consume_err(err);
    }
    std::pair<float, float> canvas_text_size(
        std::string_view text, const caliper_ui::UiCanvasTextOptions& opts) const override {
        const ImVec2 sz = surface_.measure_text(text, to_text(opts));
        return {sz.x, sz.y};
    }

private:
    caliper_ui::VectorSurface surface_;
};

}  // namespace caliper_ui::test
