#include "runtime/interface_engine/ui_vector.h"

#include "runtime/interface_engine/ui_plane_geometry.h"
#include "runtime/interface_engine/ui_tessellation.h"
#include "runtime/interface_engine/ui_vector_hit.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_ui {
namespace {

constexpr float kHalfPi = 1.57079265358979323846f;
constexpr int kMaxCurveDepth = 10;

inline ImU32 scale_alpha(std::uint32_t rgba8, float factor) {
    const float a = static_cast<float>((rgba8 >> 24) & 0xFFu) * factor;
    const float clamped = std::max(0.0f, std::min(255.0f, a));
    const std::uint32_t ai = static_cast<std::uint32_t>(std::floor(clamped + 0.5f));
    return static_cast<ImU32>((rgba8 & 0x00FFFFFFu) | (ai << 24));
}

// Decode one UTF-8 codepoint from [p, end), advancing p by at least 1 byte.
std::uint32_t decode_utf8(const char*& p, const char* end) {
    if (p >= end)
        return 0;
    const unsigned char b0 = static_cast<unsigned char>(*p++);
    if (b0 < 0x80u)
        return b0;
    if ((b0 & 0xE0u) == 0xC0u) {
        if (p < end && (static_cast<unsigned char>(*p) & 0xC0u) == 0x80u) {
            const std::uint32_t cp =
                (static_cast<std::uint32_t>(b0 & 0x1Fu) << 6) |
                static_cast<std::uint32_t>(static_cast<unsigned char>(*p++) & 0x3Fu);
            if (cp >= 0x80u)
                return cp;
        }
        return 0xFFFDu;
    }
    if ((b0 & 0xF0u) == 0xE0u) {
        if ((end - p) >= 2 &&
            (static_cast<unsigned char>(p[0]) & 0xC0u) == 0x80u &&
            (static_cast<unsigned char>(p[1]) & 0xC0u) == 0x80u) {
            const std::uint32_t cp =
                (static_cast<std::uint32_t>(b0 & 0x0Fu) << 12) |
                (static_cast<std::uint32_t>(static_cast<unsigned char>(p[0]) & 0x3Fu) << 6) |
                static_cast<std::uint32_t>(static_cast<unsigned char>(p[1]) & 0x3Fu);
            p += 2;
            if (cp >= 0x800u && (cp < 0xD800u || cp > 0xDFFFu))
                return cp;
        }
        return 0xFFFDu;
    }
    if ((b0 & 0xF8u) == 0xF0u) {
        if ((end - p) >= 3 &&
            (static_cast<unsigned char>(p[0]) & 0xC0u) == 0x80u &&
            (static_cast<unsigned char>(p[1]) & 0xC0u) == 0x80u &&
            (static_cast<unsigned char>(p[2]) & 0xC0u) == 0x80u) {
            const std::uint32_t cp =
                (static_cast<std::uint32_t>(b0 & 0x07u) << 18) |
                (static_cast<std::uint32_t>(static_cast<unsigned char>(p[0]) & 0x3Fu) << 12) |
                (static_cast<std::uint32_t>(static_cast<unsigned char>(p[1]) & 0x3Fu) << 6) |
                static_cast<std::uint32_t>(static_cast<unsigned char>(p[2]) & 0x3Fu);
            p += 3;
            if (cp >= 0x10000u && cp <= 0x10FFFFu)
                return cp;
        }
        return 0xFFFDu;
    }
    return 0xFFFDu;
}

inline ImWchar to_imgui_wchar(std::uint32_t cp) {
    if constexpr (sizeof(ImWchar) == 2) {
        if (cp > 0xFFFFu)
            return static_cast<ImWchar>(0xFFFDu);
    }
    return static_cast<ImWchar>(cp);
}

int compute_arc_steps(double screen_radius, float abs_delta) {
    if (!std::isfinite(abs_delta) || abs_delta <= 0.0f)
        return 1;
    const double abs_delta_d = static_cast<double>(abs_delta);
    const int min_steps = std::max(1, static_cast<int>(std::ceil(abs_delta_d / kQuarterPiD)));
    if (!std::isfinite(screen_radius))
        return std::max(min_steps, 512);
    const double r = std::max(1.0, screen_radius);
    double max_step = kQuarterPiD;
    if (r > static_cast<double>(kFlatnessTolPx)) {
        const double ratio = static_cast<double>(kFlatnessTolPx) / r;
        const double cos_val = std::max(-1.0, std::min(1.0, 1.0 - ratio));
        double dtheta = 2.0 * std::acos(cos_val);
        if (dtheta <= 0.0) {
            // Preserve precision for extreme radii where 1.0 - ratio rounds to 1.0 in double.
            const double half_sin = std::min(1.0, std::sqrt(0.5 * ratio));
            dtheta = 4.0 * std::asin(half_sin);
        }
        if (std::isfinite(dtheta) && dtheta > 0.0)
            max_step = std::min(max_step, dtheta);
    }
    const double steps_d = std::ceil(abs_delta_d / max_step);
    const int steps = (std::isfinite(steps_d) && steps_d < 512.0) ? static_cast<int>(steps_d) : 512;
    return std::max(min_steps, std::min(512, steps));
}

struct ScopedDrawListTexture {
    ImDrawList* dl = nullptr;
    int base_size = 0;

    ScopedDrawListTexture(ImDrawList* draw_list, ImTextureRef tex_ref)
        : dl(draw_list) {
        if (dl != nullptr) {
            base_size = dl->_TextureStack.Size;
            dl->PushTexture(tex_ref);
        }
    }

    ~ScopedDrawListTexture() {
        if (dl != nullptr && dl->_TextureStack.Size > base_size)
            dl->PopTexture();
    }

    ScopedDrawListTexture(const ScopedDrawListTexture&) = delete;
    ScopedDrawListTexture& operator=(const ScopedDrawListTexture&) = delete;
};

}  // namespace

// ---- VectorSurface lifecycle ------------------------------------------------

VectorSurface::~VectorSurface() {
    release();
}

void VectorSurface::begin(
    ImDrawList* dl,
    ImVec2 clip_min,
    ImVec2 clip_max,
    ImVec2 origin,
    const VectorPointerScreen& pointer) {
    thread_.check();
    if (active_)
        release();

    const bool finite_origin = is_finite_pt(origin.x, origin.y);
    const bool finite_clip = is_finite_pt(clip_min.x, clip_min.y) &&
                             is_finite_pt(clip_max.x, clip_max.y);
    const ImVec2 safe_origin = finite_origin ? origin : ImVec2(0.0f, 0.0f);
    const ImVec2 safe_clip_min = finite_clip ? clip_min : ImVec2(0.0f, 0.0f);
    const ImVec2 safe_clip_max = finite_clip ? clip_max : ImVec2(0.0f, 0.0f);

    batch_.begin(dl);
    clip_min_ = safe_clip_min;
    clip_max_ = safe_clip_max;
    origin_ = safe_origin;
    pointer_ = pointer;

    pointer_inside_clip_ = finite_clip && pointer.hit_enabled &&
        safe_clip_max.x > safe_clip_min.x && safe_clip_max.y > safe_clip_min.y &&
        is_finite_pt(pointer.screen_pos.x, pointer.screen_pos.y) &&
        pointer.screen_pos.x >= safe_clip_min.x && pointer.screen_pos.x <= safe_clip_max.x &&
        pointer.screen_pos.y >= safe_clip_min.y && pointer.screen_pos.y <= safe_clip_max.y;

    live_hit_id_.clear();
    last_error_.clear();
    primitives_ = 0;
    peak_path_points_ = 0;
    peak_subpaths_ = 0;
    peak_transform_depth_ = 0;

    transform_stack_.clear();
    root_transform_ = Affine2D::translation(safe_origin.x, safe_origin.y);
    current_transform_ = root_transform_;

    subpaths_.clear();
    total_path_points_ = 0;
    scratch_subpaths_.clear();
    last_emit_source_ = LastEmitSource::None;
    last_emit_was_fill_ = false;

    active_ = true;
    clip_pushed_ = false;
    clip_stack_base_ = 0;
    entry_cursor_ = DrawListCursor{};
    if (dl != nullptr) {
        entry_cursor_ = DrawListCursor::capture(*dl);

        if (dl->CmdBuffer.Size == 0)
            dl->AddDrawCmd();
        const ImVec2 safe_max(
            std::max(safe_clip_min.x, safe_clip_max.x),
            std::max(safe_clip_min.y, safe_clip_max.y));
        clip_stack_base_ = dl->_ClipRectStack.Size;
        const bool intersect = (dl->_ClipRectStack.Size > 0);
        dl->PushClipRect(safe_clip_min, safe_max, intersect);
        clip_pushed_ = true;
    }
}

void VectorSurface::flush() {
    thread_.check();
    if (active_)
        batch_.flush();
}

std::string VectorSurface::finish() {
    thread_.check();
    batch_.flush();
    std::string hit = live_hit_id_;
    release();
    return hit;
}

void VectorSurface::unwind() {
    thread_.check();
    release();
}

VectorCheckpoint VectorSurface::checkpoint() const {
    thread_.check();
    VectorCheckpoint cp;
    cp.active = active_;
    cp.clip_pushed = clip_pushed_;
    cp.clip_stack_base = clip_stack_base_;
    cp.clip_min = clip_min_;
    cp.clip_max = clip_max_;
    cp.origin = origin_;
    cp.pointer = pointer_;
    cp.pointer_inside_clip = pointer_inside_clip_;

    cp.transform_depth = transform_stack_.size();
    cp.root_transform = root_transform_;
    cp.current_transform = current_transform_;
    cp.transform_stack = transform_stack_;

    cp.subpath_count = subpaths_.size();
    cp.tail_subpath_points = subpaths_.empty() ? 0u : subpaths_.back().points.size();
    cp.tail_subpath_closed = subpaths_.empty() ? false : subpaths_.back().closed;
    cp.total_path_points = total_path_points_;
    cp.saved_subpaths_.reserve(subpaths_.size());
    for (const Subpath& sub : subpaths_) {
        cp.saved_subpaths_.push_back(VectorCheckpoint::SavedSubpath{sub.points, sub.closed});
    }

    cp.live_hit_id = live_hit_id_;
    cp.primitives = primitives_;
    cp.emitted = batch_.counts();
    cp.last_error = last_error_;

    cp.draw_list = batch_.draw_list();
    if (cp.draw_list != nullptr)
        cp.cursor = DrawListCursor::capture(*cp.draw_list);
    return cp;
}

void VectorSurface::rewind_to(const VectorCheckpoint& cp) {
    thread_.check();
    batch_.rewind(cp.emitted);
    scratch_subpaths_.clear();

    ImDrawList* const dl = batch_.draw_list();
    if (!cp.active) {
        if (active_ && dl != nullptr)
            entry_cursor_.restore(*dl);
        batch_.end();
        active_ = false;
        clip_pushed_ = false;
        clip_stack_base_ = 0;
        entry_cursor_ = DrawListCursor{};
    } else if (active_) {
        if (dl != nullptr && dl == cp.draw_list) {
            cp.cursor.restore(*dl);
            clip_stack_base_ = cp.clip_stack_base;
            clip_pushed_ = cp.clip_pushed && (dl->_ClipRectStack.Size > clip_stack_base_);
        } else if (dl == nullptr && cp.draw_list == nullptr) {
            clip_pushed_ = false;
            clip_stack_base_ = 0;
        }
    }

    clip_min_ = cp.clip_min;
    clip_max_ = cp.clip_max;
    origin_ = cp.origin;
    pointer_ = cp.pointer;
    pointer_inside_clip_ = cp.pointer_inside_clip;

    root_transform_ = cp.root_transform;
    current_transform_ = cp.current_transform;
    transform_stack_ = cp.transform_stack;

    subpaths_.clear();
    subpaths_.reserve(cp.saved_subpaths_.size());
    for (const auto& saved : cp.saved_subpaths_) {
        Subpath sub;
        sub.points = saved.points;
        sub.closed = saved.closed;
        subpaths_.push_back(std::move(sub));
    }
    total_path_points_ = cp.total_path_points;

    live_hit_id_ = cp.live_hit_id;
    primitives_ = cp.primitives;
    last_error_ = cp.last_error;
}

// ---- Transform stack --------------------------------------------------------

bool VectorSurface::push_transform() {
    thread_.check();
    transform_stack_.push_back(current_transform_);
    if (transform_stack_.size() > peak_transform_depth_)
        peak_transform_depth_ = transform_stack_.size();
    return true;
}

bool VectorSurface::pop_transform() {
    thread_.check();
    if (transform_stack_.empty()) {
        last_error_ = "vector transform stack underflow";
        return false;
    }
    current_transform_ = transform_stack_.back();
    transform_stack_.pop_back();
    return true;
}

void VectorSurface::reset_transform() {
    thread_.check();
    current_transform_ = root_transform_;
}

void VectorSurface::translate(float dx, float dy) {
    thread_.check();
    if (!is_finite_pt(dx, dy)) {
        last_error_ = "vector transform translate arguments must be finite";
        return;
    }
    const Affine2D next = current_transform_.multiply(Affine2D::translation(dx, dy));
    if (!is_finite_affine(next)) {
        last_error_ = "vector transform matrix overflow";
        return;
    }
    current_transform_ = next;
}

void VectorSurface::rotate(float radians) {
    thread_.check();
    if (!std::isfinite(radians)) {
        last_error_ = "vector transform rotate argument must be finite";
        return;
    }
    const Affine2D next = current_transform_.multiply(Affine2D::rotation(radians));
    if (!is_finite_affine(next)) {
        last_error_ = "vector transform matrix overflow";
        return;
    }
    current_transform_ = next;
}

void VectorSurface::scale(float sx, float sy) {
    thread_.check();
    if (!is_finite_pt(sx, sy)) {
        last_error_ = "vector transform scale arguments must be finite";
        return;
    }
    const Affine2D next = current_transform_.multiply(Affine2D::scaling(sx, sy));
    if (!is_finite_affine(next)) {
        last_error_ = "vector transform matrix overflow";
        return;
    }
    current_transform_ = next;
}

ImVec2 VectorSurface::to_screen(float lx, float ly) const {
    thread_.check();
    return current_transform_.apply(lx, ly);
}

ImVec2 VectorSurface::to_local(float sx, float sy) const {
    thread_.check();
    return current_transform_.apply_inverse(sx, sy);
}

VectorLocalPointer VectorSurface::local_pointer() const {
    thread_.check();
    VectorLocalPointer out;
    const ImVec2 cur = current_transform_.apply_inverse(pointer_.screen_pos.x, pointer_.screen_pos.y);
    const ImVec2 prev = current_transform_.apply_inverse(
        pointer_.screen_pos.x - pointer_.screen_delta.x,
        pointer_.screen_pos.y - pointer_.screen_delta.y);
    const ImVec2 press_orig = current_transform_.apply_inverse(pointer_.screen_press_origin.x, pointer_.screen_press_origin.y);

    out.x = cur.x;
    out.y = cur.y;
    out.dx = cur.x - prev.x;
    out.dy = cur.y - prev.y;
    out.origin_x = press_orig.x;
    out.origin_y = press_orig.y;
    out.drag_x = cur.x - press_orig.x;
    out.drag_y = cur.y - press_orig.y;
    out.hovered = pointer_.hovered;
    out.active = pointer_.active;
    out.down = pointer_.down;
    out.pressed = pointer_.pressed;
    const float sdx = pointer_.screen_pos.x - pointer_.screen_press_origin.x;
    const float sdy = pointer_.screen_pos.y - pointer_.screen_press_origin.y;
    out.dragging = pointer_.down && (pointer_.active || (sdx * sdx + sdy * sdy) > 0.0f);
    out.released = pointer_.released;
    out.clicked = pointer_.clicked;
    out.double_clicked = pointer_.double_clicked;
    return out;
}

// ---- Path builder -----------------------------------------------------------

void VectorSurface::release() {
    ImDrawList* const dl = batch_.draw_list();
    if (clip_pushed_ && dl != nullptr) {
        if (dl->_ClipRectStack.Size > clip_stack_base_)
            dl->PopClipRect();
        clip_pushed_ = false;
    }
    batch_.end();
    clip_stack_base_ = 0;
    entry_cursor_ = DrawListCursor{};
    active_ = false;
    pointer_inside_clip_ = false;
    live_hit_id_.clear();
    transform_stack_.clear();
    current_transform_ = root_transform_;
    subpaths_.clear();
    total_path_points_ = 0;
    scratch_subpaths_.clear();
}

bool VectorSurface::consume_primitive() {
    ++primitives_;
    return true;
}

bool VectorSurface::start_subpath(
    std::vector<Subpath>& target,
    std::size_t& point_counter,
    ImVec2 sp) {
    if (!is_finite_pt(sp.x, sp.y)) {
        last_error_ = "vector path point must be finite";
        return false;
    }
    Subpath sub;
    sub.points.push_back(sp);
    sub.closed = false;
    target.push_back(std::move(sub));
    ++point_counter;
    if (target.size() > peak_subpaths_)
        peak_subpaths_ = target.size();
    if (point_counter > peak_path_points_)
        peak_path_points_ = point_counter;
    return true;
}

bool VectorSurface::append_point(
    std::vector<Subpath>& target,
    std::size_t& point_counter,
    ImVec2 sp) {
    if (!is_finite_pt(sp.x, sp.y)) {
        last_error_ = "vector path point must be finite";
        return false;
    }
    if (target.empty())
        return start_subpath(target, point_counter, sp);
    if (target.back().closed) {
        const ImVec2 restart = target.back().points.empty() ? sp : target.back().points.front();
        if (!start_subpath(target, point_counter, restart))
            return false;
    }
    target.back().points.push_back(sp);
    ++point_counter;
    if (point_counter > peak_path_points_)
        peak_path_points_ = point_counter;
    return true;
}

bool VectorSurface::flatten_quad_into(
    std::vector<Subpath>& target,
    std::size_t& point_counter,
    ImVec2 p0,
    ImVec2 p1,
    ImVec2 p2,
    int depth) {
    if (!is_finite_pt(p0.x, p0.y) || !is_finite_pt(p1.x, p1.y) || !is_finite_pt(p2.x, p2.y)) {
        last_error_ = "vector path point must be finite";
        return false;
    }
    // Exact maximum deviation of B(t) from chord L(t) is 0.25 * ||p0 - 2*p1 + p2||.
    const double dx = static_cast<double>(p0.x) - 2.0 * static_cast<double>(p1.x) + static_cast<double>(p2.x);
    const double dy = static_cast<double>(p0.y) - 2.0 * static_cast<double>(p1.y) + static_cast<double>(p2.y);
    const double thresh = 4.0 * static_cast<double>(kFlatnessTolPx);
    if (depth >= kMaxCurveDepth || (dx * dx + dy * dy) <= thresh * thresh)
        return append_point(target, point_counter, p2);

    const ImVec2 p01 = vec_mid(p0, p1);
    const ImVec2 p12 = vec_mid(p1, p2);
    const ImVec2 p012 = vec_mid(p01, p12);
    if (!flatten_quad_into(target, point_counter, p0, p01, p012, depth + 1))
        return false;
    return flatten_quad_into(target, point_counter, p012, p12, p2, depth + 1);
}

bool VectorSurface::flatten_cubic_into(
    std::vector<Subpath>& target,
    std::size_t& point_counter,
    ImVec2 p0,
    ImVec2 p1,
    ImVec2 p2,
    ImVec2 p3,
    int depth) {
    if (!is_finite_pt(p0.x, p0.y) || !is_finite_pt(p1.x, p1.y) ||
        !is_finite_pt(p2.x, p2.y) || !is_finite_pt(p3.x, p3.y)) {
        last_error_ = "vector path point must be finite";
        return false;
    }
    // Upper bound on max ||B(t) - L(t)|| is 0.25 * max(||u||, ||v||) with
    // u = 3*p1 - 2*p0 - p3 and v = 3*p2 - p0 - 2*p3.
    const double ux = 3.0 * static_cast<double>(p1.x) - 2.0 * static_cast<double>(p0.x) - static_cast<double>(p3.x);
    const double uy = 3.0 * static_cast<double>(p1.y) - 2.0 * static_cast<double>(p0.y) - static_cast<double>(p3.y);
    const double vx = 3.0 * static_cast<double>(p2.x) - static_cast<double>(p0.x) - 2.0 * static_cast<double>(p3.x);
    const double vy = 3.0 * static_cast<double>(p2.y) - static_cast<double>(p0.y) - 2.0 * static_cast<double>(p3.y);
    const double u_sq = ux * ux + uy * uy;
    const double v_sq = vx * vx + vy * vy;
    const double thresh = 4.0 * static_cast<double>(kFlatnessTolPx);
    if (depth >= kMaxCurveDepth || std::max(u_sq, v_sq) <= thresh * thresh)
        return append_point(target, point_counter, p3);

    const ImVec2 p01 = vec_mid(p0, p1);
    const ImVec2 p12 = vec_mid(p1, p2);
    const ImVec2 p23 = vec_mid(p2, p3);
    const ImVec2 p012 = vec_mid(p01, p12);
    const ImVec2 p123 = vec_mid(p12, p23);
    const ImVec2 p0123 = vec_mid(p012, p123);
    if (!flatten_cubic_into(target, point_counter, p0, p01, p012, p0123, depth + 1))
        return false;
    return flatten_cubic_into(target, point_counter, p0123, p123, p23, p3, depth + 1);
}

bool VectorSurface::append_arc_into(
    std::vector<Subpath>& target,
    std::size_t& point_counter,
    float cx,
    float cy,
    float radius,
    float a0,
    float a1,
    bool ccw,
    bool connect_to_existing) {
    if (!is_finite_pt(cx, cy) || !std::isfinite(radius) ||
        !std::isfinite(a0) || !std::isfinite(a1) || radius < 0.0f) {
        last_error_ = "vector arc parameters must be finite with non-negative radius";
        return false;
    }
    if (radius == 0.0f) {
        const ImVec2 center_s = current_transform_.apply(cx, cy);
        if (!is_finite_pt(center_s.x, center_s.y)) {
            last_error_ = "vector path point must be finite";
            return false;
        }
        return connect_to_existing
            ? append_point(target, point_counter, center_s)
            : start_subpath(target, point_counter, center_s);
    }

    double delta_d = static_cast<double>(a1) - static_cast<double>(a0);
    if (!std::isfinite(delta_d)) {
        last_error_ = "vector arc angle delta must be finite";
        return false;
    }
    if (std::fabs(delta_d) >= kTwoPiD) {
        delta_d = ccw ? -kTwoPiD : kTwoPiD;
    } else if (!ccw) {
        if (delta_d < 0.0) {
            delta_d = std::fmod(delta_d, kTwoPiD);
            if (delta_d <= 0.0)
                delta_d += kTwoPiD;
        }
    } else {
        if (delta_d > 0.0) {
            delta_d = std::fmod(delta_d, kTwoPiD);
            if (delta_d >= 0.0)
                delta_d -= kTwoPiD;
        }
    }
    if (!std::isfinite(delta_d)) {
        last_error_ = "vector arc angle delta must be finite";
        return false;
    }

    const double a0_mod = std::fmod(static_cast<double>(a0), kTwoPiD);
    if (!std::isfinite(a0_mod)) {
        last_error_ = "vector arc start angle must be finite";
        return false;
    }

    const double frob = std::sqrt(
        static_cast<double>(current_transform_.a) * current_transform_.a +
        static_cast<double>(current_transform_.b) * current_transform_.b +
        static_cast<double>(current_transform_.c) * current_transform_.c +
        static_cast<double>(current_transform_.d) * current_transform_.d);
    const double screen_r = static_cast<double>(radius) * std::max(1e-3, frob);
    const int steps = (delta_d == 0.0) ? 0 : compute_arc_steps(screen_r, static_cast<float>(std::fabs(delta_d)));

    const float first_lx = static_cast<float>(static_cast<double>(cx) + static_cast<double>(radius) * std::cos(a0_mod));
    const float first_ly = static_cast<float>(static_cast<double>(cy) + static_cast<double>(radius) * std::sin(a0_mod));
    const ImVec2 p_first = is_finite_pt(first_lx, first_ly)
        ? current_transform_.apply(first_lx, first_ly)
        : ImVec2(std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN());
    if (!is_finite_pt(p_first.x, p_first.y)) {
        last_error_ = "vector path point must be finite";
        return false;
    }

    if (connect_to_existing && !target.empty() && !target.back().closed) {
        if (!append_point(target, point_counter, p_first))
            return false;
    } else {
        if (!start_subpath(target, point_counter, p_first))
            return false;
    }

    for (int i = 1; i <= steps; ++i) {
        const double angle = a0_mod + delta_d * (static_cast<double>(i) / static_cast<double>(steps));
        const float lx = static_cast<float>(static_cast<double>(cx) + static_cast<double>(radius) * std::cos(angle));
        const float ly = static_cast<float>(static_cast<double>(cy) + static_cast<double>(radius) * std::sin(angle));
        if (!is_finite_pt(lx, ly)) {
            last_error_ = "vector path point must be finite";
            return false;
        }
        const ImVec2 sp = current_transform_.apply(lx, ly);
        if (!append_point(target, point_counter, sp))
            return false;
    }
    return true;
}

void VectorSurface::begin_path() {
    thread_.check();
    subpaths_.clear();
    total_path_points_ = 0;
}

bool VectorSurface::move_to(float x, float y) {
    thread_.check();
    if (!is_finite_pt(x, y)) {
        last_error_ = "vector move_to coordinates must be finite";
        return false;
    }
    return start_subpath(subpaths_, total_path_points_, current_transform_.apply(x, y));
}

bool VectorSurface::line_to(float x, float y) {
    thread_.check();
    if (!is_finite_pt(x, y)) {
        last_error_ = "vector line_to coordinates must be finite";
        return false;
    }
    return append_point(subpaths_, total_path_points_, current_transform_.apply(x, y));
}

bool VectorSurface::quad_to(float cx, float cy, float x, float y) {
    thread_.check();
    if (!is_finite_pt(cx, cy) || !is_finite_pt(x, y)) {
        last_error_ = "vector quad_to coordinates must be finite";
        return false;
    }
    const ImVec2 p1 = current_transform_.apply(cx, cy);
    const ImVec2 p2 = current_transform_.apply(x, y);
    if (!is_finite_pt(p1.x, p1.y) || !is_finite_pt(p2.x, p2.y)) {
        last_error_ = "vector path point must be finite";
        return false;
    }
    if (subpaths_.empty() || subpaths_.back().points.empty()) {
        if (!start_subpath(subpaths_, total_path_points_, p1))
            return false;
        return append_point(subpaths_, total_path_points_, p2);
    }
    if (subpaths_.back().closed) {
        const ImVec2 restart = subpaths_.back().points.front();
        if (!start_subpath(subpaths_, total_path_points_, restart))
            return false;
    }
    const ImVec2 p0 = subpaths_.back().points.back();
    return flatten_quad_into(subpaths_, total_path_points_, p0, p1, p2, 0);
}

bool VectorSurface::cubic_to(
    float c1x,
    float c1y,
    float c2x,
    float c2y,
    float x,
    float y) {
    thread_.check();
    if (!is_finite_pt(c1x, c1y) || !is_finite_pt(c2x, c2y) || !is_finite_pt(x, y)) {
        last_error_ = "vector cubic_to coordinates must be finite";
        return false;
    }
    const ImVec2 p1 = current_transform_.apply(c1x, c1y);
    const ImVec2 p2 = current_transform_.apply(c2x, c2y);
    const ImVec2 p3 = current_transform_.apply(x, y);
    if (!is_finite_pt(p1.x, p1.y) || !is_finite_pt(p2.x, p2.y) || !is_finite_pt(p3.x, p3.y)) {
        last_error_ = "vector path point must be finite";
        return false;
    }
    if (subpaths_.empty() || subpaths_.back().points.empty()) {
        if (!start_subpath(subpaths_, total_path_points_, p1))
            return false;
        return flatten_cubic_into(subpaths_, total_path_points_, p1, p1, p2, p3, 0);
    }
    if (subpaths_.back().closed) {
        const ImVec2 restart = subpaths_.back().points.front();
        if (!start_subpath(subpaths_, total_path_points_, restart))
            return false;
    }
    const ImVec2 p0 = subpaths_.back().points.back();
    return flatten_cubic_into(subpaths_, total_path_points_, p0, p1, p2, p3, 0);
}

bool VectorSurface::arc_to(
    float cx,
    float cy,
    float radius,
    float a0,
    float a1,
    bool ccw) {
    thread_.check();
    return append_arc_into(subpaths_, total_path_points_, cx, cy, radius, a0, a1, ccw, true);
}

bool VectorSurface::close_path() {
    thread_.check();
    if (subpaths_.empty() || subpaths_.back().points.empty())
        return true;
    subpaths_.back().closed = true;
    return true;
}

// ---- Fill emission ----------------------------------------------------------

bool VectorSurface::emit_fill(
    const std::vector<Subpath>& paths,
    std::uint32_t rgba8,
    const FillOptions& opts) {
    const bool has_pad = std::isfinite(opts.hit_padding) && opts.hit_padding > 0.0f;
    const std::size_t min_pts = has_pad ? 2u : 3u;
    bool has_fillable = false;
    for (const Subpath& sub : paths) {
        if (sub.points.size() >= min_pts) {
            has_fillable = true;
            break;
        }
    }
    if (!has_fillable)
        return false;
    if (!consume_primitive())
        return false;

    last_emit_source_ = (&paths == &subpaths_) ? LastEmitSource::Subpaths : LastEmitSource::Scratch;
    last_emit_was_fill_ = true;

    const bool hit = pointer_inside_clip_ && hit_test_fill(paths, opts, pointer_.screen_pos);
    if (hit && !opts.id.empty())
        live_hit_id_ = opts.id;

    tessellate_fill(paths, static_cast<ImU32>(rgba8), opts, batch_);
    return hit;
}

// ---- Stroke emission --------------------------------------------------------

bool VectorSurface::emit_stroke(
    const std::vector<Subpath>& paths,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    if (!std::isfinite(width) || width <= 0.0f || paths.empty())
        return false;
    bool has_points = false;
    for (const Subpath& sub : paths) {
        if (!sub.points.empty()) {
            has_points = true;
            break;
        }
    }
    if (!has_points)
        return false;

    const float scale_m = opts.screen_space_width ? 1.0f : current_transform_.scale_metric();
    const float eff_width = width * scale_m;
    if (!std::isfinite(eff_width) || eff_width <= 0.0f)
        return false;

    if (!consume_primitive())
        return false;

    ImU32 draw_col = static_cast<ImU32>(rgba8);
    float geom_width = eff_width;
    if (geom_width < 1.0f) {
        draw_col = scale_alpha(rgba8, geom_width);
        geom_width = 1.0f;
    }

    last_emit_source_ = (&paths == &subpaths_) ? LastEmitSource::Subpaths : LastEmitSource::Scratch;
    last_emit_was_fill_ = false;

    const bool hit = pointer_inside_clip_ && hit_test_stroke(paths, geom_width, opts, pointer_.screen_pos);
    if (hit && !opts.id.empty())
        live_hit_id_ = opts.id;

    tessellate_stroke(paths, draw_col, geom_width, opts, /*close_polygons=*/false, batch_);
    return hit;
}

void VectorSurface::emit_highlight_last(
    std::uint32_t ring_rgba8,
    std::uint32_t halo_rgba8,
    float ring_width,
    float halo_width) {
    thread_.check();
    if (!active_ || last_emit_source_ == LastEmitSource::None)
        return;
    StrokeOptions hl_opts;
    hl_opts.join = LineJoin::Round;
    hl_opts.cap = LineCap::Round;
    hl_opts.screen_space_width = true;
    hl_opts.anti_aliased = true;

    std::vector<Subpath> text_paths;
    const std::vector<Subpath>* target = nullptr;
    bool force_close = last_emit_was_fill_;
    if (last_emit_source_ == LastEmitSource::Subpaths) {
        target = &subpaths_;
    } else if (last_emit_source_ == LastEmitSource::Scratch) {
        target = &scratch_subpaths_;
    } else if (last_emit_source_ == LastEmitSource::TextBox) {
        Subpath sp;
        sp.closed = true;
        sp.points.assign(last_text_quad_, last_text_quad_ + 4);
        text_paths.push_back(std::move(sp));
        target = &text_paths;
        force_close = true;
    }
    if (!target || target->empty())
        return;
    if ((halo_rgba8 & IM_COL32_A_MASK) != 0 && halo_width > 0.0f) {
        if (!consume_primitive()) return;
        tessellate_stroke(*target, static_cast<ImU32>(halo_rgba8), halo_width, hl_opts, force_close, batch_);
    }
    if ((ring_rgba8 & IM_COL32_A_MASK) != 0 && ring_width > 0.0f) {
        if (!consume_primitive()) return;
        tessellate_stroke(*target, static_cast<ImU32>(ring_rgba8), ring_width, hl_opts, force_close, batch_);
    }
}

bool VectorSurface::fill(std::uint32_t rgba8, const FillOptions& opts) {
    thread_.check();
    return emit_fill(subpaths_, rgba8, opts);
}

bool VectorSurface::stroke(std::uint32_t rgba8, float width, const StrokeOptions& opts) {
    thread_.check();
    return emit_stroke(subpaths_, rgba8, width, opts);
}

// ---- Convenience shapes -----------------------------------------------------

bool VectorSurface::polygon_filled(
    const ImVec2* pts,
    std::size_t count,
    std::uint32_t rgba8,
    const FillOptions& opts) {
    thread_.check();
    if (!pts || count < 3)
        return false;
    scratch_subpaths_.clear();
    std::size_t counter = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (!is_finite_pt(pts[i].x, pts[i].y)) {
            last_error_ = "vector polygon point must be finite";
            return false;
        }
        const ImVec2 sp = current_transform_.apply(pts[i].x, pts[i].y);
        const bool ok = (i == 0)
            ? start_subpath(scratch_subpaths_, counter, sp)
            : append_point(scratch_subpaths_, counter, sp);
        if (!ok)
            return false;
    }
    scratch_subpaths_.back().closed = true;
    return emit_fill(scratch_subpaths_, rgba8, opts);
}

bool VectorSurface::polygon_filled(
    const std::vector<ImVec2>& pts,
    std::uint32_t rgba8,
    const FillOptions& opts) {
    thread_.check();
    return polygon_filled(pts.data(), pts.size(), rgba8, opts);
}

bool VectorSurface::polyline_stroked(
    const ImVec2* pts,
    std::size_t count,
    bool closed,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    thread_.check();
    if (!pts || count == 0 || !std::isfinite(width) || width <= 0.0f)
        return false;
    scratch_subpaths_.clear();
    std::size_t counter = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (!is_finite_pt(pts[i].x, pts[i].y)) {
            last_error_ = "vector polyline point must be finite";
            return false;
        }
        const ImVec2 sp = current_transform_.apply(pts[i].x, pts[i].y);
        const bool ok = (i == 0)
            ? start_subpath(scratch_subpaths_, counter, sp)
            : append_point(scratch_subpaths_, counter, sp);
        if (!ok)
            return false;
    }
    scratch_subpaths_.back().closed = closed;
    return emit_stroke(scratch_subpaths_, rgba8, width, opts);
}

bool VectorSurface::polyline_stroked(
    const std::vector<ImVec2>& pts,
    bool closed,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    thread_.check();
    return polyline_stroked(pts.data(), pts.size(), closed, rgba8, width, opts);
}

bool VectorSurface::rect_filled(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t rgba8,
    const FillOptions& opts) {
    thread_.check();
    if (!is_finite_pt(x, y) || !is_finite_pt(w, h))
        return false;
    const float x0 = std::min(x, x + w);
    const float x1 = std::max(x, x + w);
    const float y0 = std::min(y, y + h);
    const float y1 = std::max(y, y + h);
    if (!is_finite_pt(x0, y0) || !is_finite_pt(x1, y1))
        return false;
    if (x1 <= x0 || y1 <= y0)
        return false;
    const ImVec2 quad[4] = {
        ImVec2(x0, y0),
        ImVec2(x1, y0),
        ImVec2(x1, y1),
        ImVec2(x0, y1),
    };
    return polygon_filled(quad, 4, rgba8, opts);
}

bool VectorSurface::rect_stroked(
    float x,
    float y,
    float w,
    float h,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    thread_.check();
    if (!is_finite_pt(x, y) || !is_finite_pt(w, h) || !std::isfinite(width) || width <= 0.0f)
        return false;
    const float x0 = std::min(x, x + w);
    const float x1 = std::max(x, x + w);
    const float y0 = std::min(y, y + h);
    const float y1 = std::max(y, y + h);
    if (!is_finite_pt(x0, y0) || !is_finite_pt(x1, y1))
        return false;
    if (x1 <= x0 && y1 <= y0)
        return false;
    const ImVec2 quad[4] = {
        ImVec2(x0, y0),
        ImVec2(x1, y0),
        ImVec2(x1, y1),
        ImVec2(x0, y1),
    };
    return polyline_stroked(quad, 4, true, rgba8, width, opts);
}

bool VectorSurface::rounded_rect_filled(
    float x,
    float y,
    float w,
    float h,
    float radius,
    std::uint32_t rgba8,
    const FillOptions& opts) {
    thread_.check();
    if (!is_finite_pt(x, y) || !is_finite_pt(w, h) || !std::isfinite(radius))
        return false;
    const float x0 = std::min(x, x + w);
    const float x1 = std::max(x, x + w);
    const float y0 = std::min(y, y + h);
    const float y1 = std::max(y, y + h);
    if (!is_finite_pt(x0, y0) || !is_finite_pt(x1, y1))
        return false;
    if (x1 <= x0 || y1 <= y0)
        return false;
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    if (!is_finite_pt(dx, dy))
        return false;
    const float r = std::max(0.0f, std::min(radius, 0.5f * std::min(dx, dy)));
    if (r <= 1e-4f)
        return rect_filled(x0, y0, dx, dy, rgba8, opts);

    scratch_subpaths_.clear();
    std::size_t counter = 0;
    if (!append_arc_into(scratch_subpaths_, counter, x1 - r, y0 + r, r, -kHalfPi, 0.0f, false, false))
        return false;
    if (!append_arc_into(scratch_subpaths_, counter, x1 - r, y1 - r, r, 0.0f, kHalfPi, false, true))
        return false;
    if (!append_arc_into(scratch_subpaths_, counter, x0 + r, y1 - r, r, kHalfPi, kPi, false, true))
        return false;
    if (!append_arc_into(scratch_subpaths_, counter, x0 + r, y0 + r, r, kPi, kPi + kHalfPi, false, true))
        return false;
    scratch_subpaths_.back().closed = true;
    return emit_fill(scratch_subpaths_, rgba8, opts);
}

bool VectorSurface::rounded_rect_stroked(
    float x,
    float y,
    float w,
    float h,
    float radius,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    thread_.check();
    if (!is_finite_pt(x, y) || !is_finite_pt(w, h) || !std::isfinite(radius) ||
        !std::isfinite(width) || width <= 0.0f) {
        return false;
    }
    const float x0 = std::min(x, x + w);
    const float x1 = std::max(x, x + w);
    const float y0 = std::min(y, y + h);
    const float y1 = std::max(y, y + h);
    if (!is_finite_pt(x0, y0) || !is_finite_pt(x1, y1))
        return false;
    if (x1 <= x0 && y1 <= y0)
        return false;
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    if (!is_finite_pt(dx, dy))
        return false;
    const float r = std::max(0.0f, std::min(radius, 0.5f * std::min(dx, dy)));
    if (r <= 1e-4f)
        return rect_stroked(x0, y0, dx, dy, rgba8, width, opts);

    scratch_subpaths_.clear();
    std::size_t counter = 0;
    if (!append_arc_into(scratch_subpaths_, counter, x1 - r, y0 + r, r, -kHalfPi, 0.0f, false, false))
        return false;
    if (!append_arc_into(scratch_subpaths_, counter, x1 - r, y1 - r, r, 0.0f, kHalfPi, false, true))
        return false;
    if (!append_arc_into(scratch_subpaths_, counter, x0 + r, y1 - r, r, kHalfPi, kPi, false, true))
        return false;
    if (!append_arc_into(scratch_subpaths_, counter, x0 + r, y0 + r, r, kPi, kPi + kHalfPi, false, true))
        return false;
    scratch_subpaths_.back().closed = true;
    return emit_stroke(scratch_subpaths_, rgba8, width, opts);
}

bool VectorSurface::circle_filled(
    float cx,
    float cy,
    float radius,
    std::uint32_t rgba8,
    const FillOptions& opts) {
    thread_.check();
    return ellipse_filled(cx, cy, radius, radius, rgba8, opts);
}

bool VectorSurface::circle_stroked(
    float cx,
    float cy,
    float radius,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    thread_.check();
    return ellipse_stroked(cx, cy, radius, radius, rgba8, width, opts);
}

bool VectorSurface::ellipse_filled(
    float cx,
    float cy,
    float rx,
    float ry,
    std::uint32_t rgba8,
    const FillOptions& opts) {
    thread_.check();
    if (!is_finite_pt(cx, cy) || !is_finite_pt(rx, ry) || rx <= 0.0f || ry <= 0.0f)
        return false;
    const double frob = std::sqrt(
        static_cast<double>(current_transform_.a) * current_transform_.a +
        static_cast<double>(current_transform_.b) * current_transform_.b +
        static_cast<double>(current_transform_.c) * current_transform_.c +
        static_cast<double>(current_transform_.d) * current_transform_.d);
    const double screen_r = static_cast<double>(std::max(rx, ry)) * std::max(1e-3, frob);
    const int steps = std::max(8, compute_arc_steps(screen_r, kTwoPi));

    scratch_subpaths_.clear();
    std::size_t counter = 0;
    for (int i = 0; i < steps; ++i) {
        const float angle = kTwoPi * (static_cast<float>(i) / static_cast<float>(steps));
        const ImVec2 sp = current_transform_.apply(cx + rx * std::cos(angle), cy + ry * std::sin(angle));
        const bool ok = (i == 0)
            ? start_subpath(scratch_subpaths_, counter, sp)
            : append_point(scratch_subpaths_, counter, sp);
        if (!ok)
            return false;
    }
    scratch_subpaths_.back().closed = true;
    return emit_fill(scratch_subpaths_, rgba8, opts);
}

bool VectorSurface::ellipse_stroked(
    float cx,
    float cy,
    float rx,
    float ry,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    thread_.check();
    if (!is_finite_pt(cx, cy) || !is_finite_pt(rx, ry) || rx <= 0.0f || ry <= 0.0f ||
        !std::isfinite(width) || width <= 0.0f) {
        return false;
    }
    const double frob = std::sqrt(
        static_cast<double>(current_transform_.a) * current_transform_.a +
        static_cast<double>(current_transform_.b) * current_transform_.b +
        static_cast<double>(current_transform_.c) * current_transform_.c +
        static_cast<double>(current_transform_.d) * current_transform_.d);
    const double screen_r = static_cast<double>(std::max(rx, ry)) * std::max(1e-3, frob);
    const int steps = std::max(8, compute_arc_steps(screen_r, kTwoPi));

    scratch_subpaths_.clear();
    std::size_t counter = 0;
    for (int i = 0; i < steps; ++i) {
        const float angle = kTwoPi * (static_cast<float>(i) / static_cast<float>(steps));
        const ImVec2 sp = current_transform_.apply(cx + rx * std::cos(angle), cy + ry * std::sin(angle));
        const bool ok = (i == 0)
            ? start_subpath(scratch_subpaths_, counter, sp)
            : append_point(scratch_subpaths_, counter, sp);
        if (!ok)
            return false;
    }
    scratch_subpaths_.back().closed = true;
    return emit_stroke(scratch_subpaths_, rgba8, width, opts);
}

bool VectorSurface::line(
    float x1,
    float y1,
    float x2,
    float y2,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    thread_.check();
    const ImVec2 seg[2] = {ImVec2(x1, y1), ImVec2(x2, y2)};
    return polyline_stroked(seg, 2, false, rgba8, width, opts);
}

bool VectorSurface::bezier_cubic(
    float x0,
    float y0,
    float c1x,
    float c1y,
    float c2x,
    float c2y,
    float x3,
    float y3,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    thread_.check();
    if (!is_finite_pt(x0, y0) || !is_finite_pt(c1x, c1y) ||
        !is_finite_pt(c2x, c2y) || !is_finite_pt(x3, y3) ||
        !std::isfinite(width) || width <= 0.0f) {
        return false;
    }
    const ImVec2 p0 = current_transform_.apply(x0, y0);
    const ImVec2 p1 = current_transform_.apply(c1x, c1y);
    const ImVec2 p2 = current_transform_.apply(c2x, c2y);
    const ImVec2 p3 = current_transform_.apply(x3, y3);
    if (!is_finite_pt(p0.x, p0.y) || !is_finite_pt(p1.x, p1.y) ||
        !is_finite_pt(p2.x, p2.y) || !is_finite_pt(p3.x, p3.y)) {
        last_error_ = "vector path point must be finite";
        return false;
    }
    scratch_subpaths_.clear();
    std::size_t counter = 0;
    if (!start_subpath(scratch_subpaths_, counter, p0))
        return false;
    if (!flatten_cubic_into(scratch_subpaths_, counter, p0, p1, p2, p3, 0))
        return false;
    return emit_stroke(scratch_subpaths_, rgba8, width, opts);
}

bool VectorSurface::bezier_quad(
    float x0,
    float y0,
    float cx,
    float cy,
    float x2,
    float y2,
    std::uint32_t rgba8,
    float width,
    const StrokeOptions& opts) {
    thread_.check();
    if (!is_finite_pt(x0, y0) || !is_finite_pt(cx, cy) || !is_finite_pt(x2, y2) ||
        !std::isfinite(width) || width <= 0.0f) {
        return false;
    }
    const ImVec2 p0 = current_transform_.apply(x0, y0);
    const ImVec2 p1 = current_transform_.apply(cx, cy);
    const ImVec2 p2 = current_transform_.apply(x2, y2);
    if (!is_finite_pt(p0.x, p0.y) || !is_finite_pt(p1.x, p1.y) || !is_finite_pt(p2.x, p2.y)) {
        last_error_ = "vector path point must be finite";
        return false;
    }
    scratch_subpaths_.clear();
    std::size_t counter = 0;
    if (!start_subpath(scratch_subpaths_, counter, p0))
        return false;
    if (!flatten_quad_into(scratch_subpaths_, counter, p0, p1, p2, 0))
        return false;
    return emit_stroke(scratch_subpaths_, rgba8, width, opts);
}

// ---- Text measurement and transformed rendering -----------------------------

void VectorSurface::resolve_font(
    const TextOptions& opts,
    ImFont** out_font,
    float* out_size) const {
    const ImDrawList* const dl = batch_.draw_list();
    ImFont* font = opts.font;
    if (!font && dl != nullptr && dl->_Data != nullptr)
        font = dl->_Data->Font;
    if (!font && ImGui::GetCurrentContext() != nullptr)
        font = ImGui::GetFont();

    float font_size = (std::isfinite(opts.font_size) && opts.font_size > 0.0f)
        ? opts.font_size
        : 0.0f;
    if (font_size <= 0.0f && dl != nullptr && dl->_Data != nullptr && dl->_Data->FontSize > 0.0f)
        font_size = dl->_Data->FontSize;
    if (font_size <= 0.0f && ImGui::GetCurrentContext() != nullptr && ImGui::GetFontSize() > 0.0f)
        font_size = ImGui::GetFontSize();
    if (font_size <= 0.0f && font != nullptr && font->LegacySize > 0.0f)
        font_size = font->LegacySize;
    if (font_size <= 0.0f || !std::isfinite(font_size))
        font_size = 13.0f;

    *out_font = font;
    *out_size = font_size;
}

ImVec2 VectorSurface::measure_text(std::string_view text, const TextOptions& opts) const {
    thread_.check();
    if (text.empty())
        return ImVec2(0.0f, 0.0f);

    ImFont* font = nullptr;
    float font_size = 13.0f;
    resolve_font(opts, &font, &font_size);

    const float bake_size = std::max(1.0f, std::min(font_size, IMGUI_FONT_SIZE_MAX));
    ImFontBaked* baked = (font != nullptr) ? font->GetFontBaked(bake_size) : nullptr;
    const double scale = (baked != nullptr && baked->Size > 0.0f)
        ? (static_cast<double>(font_size) / static_cast<double>(baked->Size))
        : 1.0;
    const double fallback_adv = static_cast<double>(font_size) * 0.6;

    double line_w = 0.0;
    double max_w = 0.0;
    int lines = 1;
    const char* p = text.data();
    const char* end = text.data() + text.size();
    while (p < end) {
        const std::uint32_t cp = decode_utf8(p, end);
        if (cp == '\n') {
            max_w = std::max(max_w, line_w);
            line_w = 0.0;
            ++lines;
            continue;
        }
        if (cp == '\r')
            continue;
        if (baked != nullptr) {
            line_w += static_cast<double>(baked->GetCharAdvance(to_imgui_wchar(cp))) * scale;
        } else {
            line_w += fallback_adv;
        }
    }
    max_w = std::max(max_w, line_w);
    const double total_h = static_cast<double>(lines) * static_cast<double>(font_size);
    const double kMaxF = static_cast<double>(std::numeric_limits<float>::max());
    const float out_w = std::isfinite(max_w) ? static_cast<float>(std::min(max_w, kMaxF)) : 0.0f;
    const float out_h = std::isfinite(total_h) ? static_cast<float>(std::min(total_h, kMaxF)) : 0.0f;
    return ImVec2(out_w, out_h);
}

bool VectorSurface::draw_text(
    float x,
    float y,
    std::string_view text,
    std::uint32_t rgba8,
    const TextOptions& opts) {
    thread_.check();
    if (!is_finite_pt(x, y) || text.empty())
        return false;
    if (!consume_primitive())
        return false;

    const float align_x = std::isfinite(opts.align_x) ? opts.align_x : 0.0f;
    const float align_y = std::isfinite(opts.align_y) ? opts.align_y : 0.0f;

    ImFont* font = nullptr;
    float font_size = 13.0f;
    resolve_font(opts, &font, &font_size);

    // Compute per-line widths and total size in one pass.
    const float bake_size = std::max(1.0f, std::min(font_size, IMGUI_FONT_SIZE_MAX));
    ImFontBaked* baked = (font != nullptr) ? font->GetFontBaked(bake_size) : nullptr;
    const float init_scale = (baked != nullptr && baked->Size > 0.0f) ? (font_size / baked->Size) : 1.0f;
    const float fallback_adv = font_size * 0.6f;

    std::vector<float> line_widths;
    float cur_line_w = 0.0f;
    float max_w = 0.0f;
    {
        const char* p = text.data();
        const char* end = text.data() + text.size();
        while (p < end) {
            const std::uint32_t cp = decode_utf8(p, end);
            if (cp == '\n') {
                line_widths.push_back(cur_line_w);
                max_w = std::max(max_w, cur_line_w);
                cur_line_w = 0.0f;
                continue;
            }
            if (cp == '\r')
                continue;
            if (baked != nullptr) {
                // Pre-load glyph so atlas texture and UVs stay immutable during emission.
                const ImFontGlyph* g = baked->FindGlyph(to_imgui_wchar(cp));
                cur_line_w += (g != nullptr ? g->AdvanceX : baked->FallbackAdvanceX) * init_scale;
            } else {
                cur_line_w += fallback_adv;
            }
        }
        line_widths.push_back(cur_line_w);
        max_w = std::max(max_w, cur_line_w);
    }

    const float total_h = static_cast<float>(line_widths.size()) * font_size;
    const float lx0 = x - max_w * align_x;
    const float ly0 = y - total_h * align_y;
    const bool layout_finite =
        std::isfinite(max_w) && std::isfinite(total_h) &&
        is_finite_pt(lx0, ly0) &&
        std::isfinite(lx0 + max_w) && std::isfinite(ly0 + total_h);

    bool hit = false;
    if (layout_finite) {
        constexpr float kTextPad = 2.0f;
        last_text_quad_[0] = current_transform_.apply(lx0 - kTextPad, ly0 - kTextPad);
        last_text_quad_[1] = current_transform_.apply(lx0 + max_w + kTextPad, ly0 - kTextPad);
        last_text_quad_[2] = current_transform_.apply(lx0 + max_w + kTextPad, ly0 + total_h + kTextPad);
        last_text_quad_[3] = current_transform_.apply(lx0 - kTextPad, ly0 + total_h + kTextPad);
        last_emit_source_ = LastEmitSource::TextBox;
        last_emit_was_fill_ = true;
    } else {
        last_emit_source_ = LastEmitSource::None;
    }
    if (layout_finite && pointer_inside_clip_ && (!opts.id.empty() || opts.test_hit)) {
        Affine2D inv;
        if (current_transform_.invert(&inv)) {
            const ImVec2 lp = inv.apply(pointer_.screen_pos.x, pointer_.screen_pos.y);
            if (is_finite_pt(lp.x, lp.y) &&
                lp.x >= lx0 && lp.x <= lx0 + max_w &&
                lp.y >= ly0 && lp.y <= ly0 + total_h) {
                if (!opts.id.empty())
                    live_hit_id_ = opts.id;
                hit = true;
            }
        }
    }

    if (!layout_finite || (rgba8 & IM_COL32_A_MASK) == 0 || font == nullptr)
        return hit;

    // Re-fetch baked data after pre-loading all glyphs.
    baked = font->GetFontBaked(bake_size);
    if (!baked)
        return hit;
    const float scale = (baked->Size > 0.0f) ? (font_size / baked->Size) : 1.0f;
    if (!std::isfinite(scale) || scale <= 0.0f)
        return hit;

    const bool pure_translation =
        std::fabs(current_transform_.a - 1.0f) < 1e-5f &&
        std::fabs(current_transform_.d - 1.0f) < 1e-5f &&
        std::fabs(current_transform_.b) < 1e-5f &&
        std::fabs(current_transform_.c) < 1e-5f;

    ImVec2 snapped_origin(0.0f, 0.0f);
    if (pure_translation) {
        const ImVec2 screen_orig = current_transform_.apply(lx0, ly0);
        if (!is_finite_pt(screen_orig.x, screen_orig.y))
            return hit;
        snapped_origin.x = std::floor(screen_orig.x + 0.5f);
        snapped_origin.y = std::floor(screen_orig.y + 0.5f);
        if (!is_finite_pt(snapped_origin.x, snapped_origin.y))
            return hit;
    }

    auto map_text_pt = [&](float lx, float ly) CALIPER_REQUIRES(thread_) -> ImVec2 {
        if (pure_translation)
            return ImVec2(snapped_origin.x + (lx - lx0), snapped_origin.y + (ly - ly0));
        return current_transform_.apply(lx, ly);
    };

    ImDrawList* const dl = batch_.draw_list();
    const bool push_tex =
        (dl != nullptr && font->OwnerAtlas != nullptr &&
         dl->_CmdHeader.TexRef != font->OwnerAtlas->TexRef);
    ScopedDrawListTexture tex_guard(
        push_tex ? dl : nullptr,
        push_tex ? font->OwnerAtlas->TexRef : ImTextureRef());

    const ImU32 col = static_cast<ImU32>(rgba8);
    const ImU32 col_untinted = col | ~IM_COL32_A_MASK;

    std::size_t line_idx = 0;
    float pen_x = lx0 + (max_w - line_widths[0]) * align_x;
    float pen_y = ly0;

    const char* p = text.data();
    const char* end = text.data() + text.size();
    while (p < end) {
        const std::uint32_t cp = decode_utf8(p, end);
        if (cp == '\n') {
            ++line_idx;
            pen_x = lx0 + (max_w - line_widths[line_idx]) * align_x;
            pen_y += font_size;
            continue;
        }
        if (cp == '\r')
            continue;

        const ImFontGlyph* glyph = baked->FindGlyph(to_imgui_wchar(cp));
        if (!glyph)
            continue;

        if (glyph->Visible && is_finite_pt(pen_x, pen_y)) {
            const float gx0 = pen_x + glyph->X0 * scale;
            const float gy0 = pen_y + glyph->Y0 * scale;
            const float gx1 = pen_x + glyph->X1 * scale;
            const float gy1 = pen_y + glyph->Y1 * scale;

            if (is_finite_pt(gx0, gy0) && is_finite_pt(gx1, gy1)) {
                const ImVec2 q0 = map_text_pt(gx0, gy0);
                const ImVec2 q1 = map_text_pt(gx1, gy0);
                const ImVec2 q2 = map_text_pt(gx1, gy1);
                const ImVec2 q3 = map_text_pt(gx0, gy1);
                if (is_finite_pt(q0.x, q0.y) && is_finite_pt(q1.x, q1.y) &&
                    is_finite_pt(q2.x, q2.y) && is_finite_pt(q3.x, q3.y)) {
                    const ImU32 gcol = glyph->Colored ? col_untinted : col;
                    batch_.push_textured_quad(
                        q0, ImVec2(glyph->U0, glyph->V0),
                        q1, ImVec2(glyph->U1, glyph->V0),
                        q2, ImVec2(glyph->U1, glyph->V1),
                        q3, ImVec2(glyph->U0, glyph->V1),
                        gcol);
                }
            }
        }
        pen_x += glyph->AdvanceX * scale;
    }

    batch_.flush();
    return hit;
}

}  // namespace caliper_ui
