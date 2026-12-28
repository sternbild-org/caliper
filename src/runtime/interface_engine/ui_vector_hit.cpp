// Implements the hit tests. Each test first compares the point with the rectangle around the path, because most shapes of
// a canvas are not at the pointer.
#include "runtime/interface_engine/ui_vector_hit.h"

#include "runtime/interface_engine/ui_plane_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace caliper_ui {
namespace {

inline int polygon_winding_number(ImVec2 p, const std::vector<ImVec2>& poly) {
    const std::size_t n = poly.size();
    if (n < 3)
        return 0;
    int winding = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const ImVec2& a = poly[i];
        const ImVec2& b = poly[(i + 1) % n];
        if (a.y <= p.y) {
            if (b.y > p.y && cross2d(a, b, p) > 0.0)
                ++winding;
        } else {
            if (b.y <= p.y && cross2d(a, b, p) < 0.0)
                --winding;
        }
    }
    return winding;
}

// The rectangle around the finite points of a path. A path with no finite point has no rectangle.
struct PathBounds {
    float min_x = std::numeric_limits<float>::infinity();
    float min_y = std::numeric_limits<float>::infinity();
    float max_x = -std::numeric_limits<float>::infinity();
    float max_y = -std::numeric_limits<float>::infinity();
    bool has_points = false;
};

PathBounds finite_bounds(const std::vector<Subpath>& paths) {
    PathBounds bounds;
    for (const Subpath& sub : paths) {
        for (const ImVec2& pt : sub.points) {
            if (!is_finite_pt(pt.x, pt.y))
                continue;
            bounds.min_x = std::min(bounds.min_x, pt.x);
            bounds.min_y = std::min(bounds.min_y, pt.y);
            bounds.max_x = std::max(bounds.max_x, pt.x);
            bounds.max_y = std::max(bounds.max_y, pt.y);
            bounds.has_points = true;
        }
    }
    return bounds;
}

}  // namespace

bool hit_test_fill(
    const std::vector<Subpath>& paths,
    const FillOptions& opts,
    ImVec2 p) {
    if ((opts.id.empty() && !opts.test_hit) || paths.empty())
        return false;

    const float pad = (std::isfinite(opts.hit_padding) && opts.hit_padding > 0.0f)
        ? opts.hit_padding
        : 0.0f;

    const PathBounds bounds = finite_bounds(paths);
    if (!bounds.has_points)
        return false;
    if (p.x < bounds.min_x - pad || p.x > bounds.max_x + pad ||
        p.y < bounds.min_y - pad || p.y > bounds.max_y + pad)
        return false;

    bool inside = false;
    if (opts.rule == FillRule::EvenOdd) {
        for (const Subpath& sub : paths) {
            if (sub.points.size() >= 3 && point_in_polygon_evenodd(p, sub.points))
                inside = !inside;
        }
    } else {
        int winding = 0;
        for (const Subpath& sub : paths) {
            if (sub.points.size() >= 3)
                winding += polygon_winding_number(p, sub.points);
        }
        inside = (winding != 0);
    }

    if (inside)
        return true;

    if (pad > 0.0f) {
        const double pad_sq = static_cast<double>(pad) * static_cast<double>(pad);
        for (const Subpath& sub : paths) {
            const std::size_t n = sub.points.size();
            if (n < 2)
                continue;
            for (std::size_t i = 0; i < n; ++i) {
                if (point_segment_dist_sq_d(p, sub.points[i], sub.points[(i + 1) % n]) <= pad_sq)
                    return true;
            }
        }
    }
    return false;
}

bool hit_test_stroke(
    const std::vector<Subpath>& paths,
    float geom_width,
    const StrokeOptions& opts,
    ImVec2 p) {
    if ((opts.id.empty() && !opts.test_hit) || paths.empty() ||
        !std::isfinite(geom_width) || geom_width <= 0.0f) {
        return false;
    }

    const float half_w = 0.5f * geom_width;
    const float pad = (std::isfinite(opts.hit_padding) && opts.hit_padding > 0.0f)
        ? opts.hit_padding
        : 0.0f;
    const double r = static_cast<double>(half_w) + static_cast<double>(pad);
    const double r_sq = r * r;
    const double pad_sq = static_cast<double>(pad) * static_cast<double>(pad);
    const float miter_limit = std::isfinite(opts.miter_limit)
        ? std::max(1.0f, opts.miter_limit)
        : 4.0f;
    const double aabb_pad = r +
        ((opts.join == LineJoin::Miter && miter_limit > 1.0f)
             ? (static_cast<double>(miter_limit) - 1.0) * r
             : 0.0);

    const PathBounds bounds = finite_bounds(paths);
    if (!bounds.has_points)
        return false;
    if (static_cast<double>(p.x) < static_cast<double>(bounds.min_x) - aabb_pad ||
        static_cast<double>(p.x) > static_cast<double>(bounds.max_x) + aabb_pad ||
        static_cast<double>(p.y) < static_cast<double>(bounds.min_y) - aabb_pad ||
        static_cast<double>(p.y) > static_cast<double>(bounds.max_y) + aabb_pad) {
        return false;
    }

    for (const Subpath& sub : paths) {
        std::vector<ImVec2> pts;
        pts.reserve(sub.points.size());
        for (const ImVec2& pt : sub.points) {
            if (!is_finite_pt(pt.x, pt.y))
                continue;
            if (pts.empty() || dist_sq_d(pts.back(), pt) > 1e-8)
                pts.push_back(pt);
        }
        if (sub.closed && pts.size() >= 2 && dist_sq_d(pts.front(), pts.back()) <= 1e-8)
            pts.pop_back();
        const std::size_t n = pts.size();
        if (n == 0)
            continue;

        if (n == 1) {
            if (opts.cap == LineCap::Round && dist_sq_d(p, pts[0]) <= r_sq)
                return true;
            if (opts.cap == LineCap::Square &&
                std::fabs(static_cast<double>(p.x) - pts[0].x) <= static_cast<double>(r) &&
                std::fabs(static_cast<double>(p.y) - pts[0].y) <= static_cast<double>(r)) {
                return true;
            }
            continue;
        }

        const std::size_t seg_count = sub.closed ? n : (n - 1);
        std::vector<ImVec2> seg_t(seg_count);
        std::vector<ImVec2> seg_n(seg_count);
        for (std::size_t i = 0; i < seg_count; ++i) {
            const ImVec2 a = pts[i];
            const ImVec2 b = pts[(i + 1) % n];
            const double dx = static_cast<double>(b.x) - static_cast<double>(a.x);
            const double dy = static_cast<double>(b.y) - static_cast<double>(a.y);
            const double len_d = std::sqrt(dx * dx + dy * dy);
            seg_t[i] = (len_d > 1e-9)
                ? ImVec2(static_cast<float>(dx / len_d), static_cast<float>(dy / len_d))
                : ImVec2(1.0f, 0.0f);
            seg_n[i] = ImVec2(-seg_t[i].y, seg_t[i].x);

            // Segment body rectangle test (flush with endpoints for exact Butt cap behavior).
            const double rx = static_cast<double>(p.x) - static_cast<double>(a.x);
            const double ry = static_cast<double>(p.y) - static_cast<double>(a.y);
            const double proj = rx * seg_t[i].x + ry * seg_t[i].y;
            const double perp = std::fabs(rx * seg_n[i].x + ry * seg_n[i].y);
            if (proj >= 0.0 && proj <= len_d && perp <= static_cast<double>(r))
                return true;
            if (pad > 0.0f && !sub.closed && opts.cap == LineCap::Butt) {
                const bool at_start_end = (i == 0 && proj < 0.0);
                const bool at_finish_end = (i + 1 == seg_count && proj > len_d);
                if (at_start_end || at_finish_end) {
                    // Rounded-box distance from open Butt cap endpoints when hit_padding > 0.
                    const double clamped_proj = std::max(0.0, std::min(len_d, proj));
                    const double clamped_perp = std::min(static_cast<double>(half_w), perp);
                    const double ex = proj - clamped_proj;
                    const double ey = perp - clamped_perp;
                    if (ex * ex + ey * ey <= pad_sq)
                        return true;
                }
            }
        }

        // Open endpoint caps.
        if (!sub.closed) {
            // Start cap at pts[0], outward tangent = -seg_t[0].
            if (opts.cap == LineCap::Round) {
                if (dist_sq_d(p, pts[0]) <= r_sq)
                    return true;
            } else if (opts.cap == LineCap::Square) {
                const double rx = static_cast<double>(p.x) - static_cast<double>(pts[0].x);
                const double ry = static_cast<double>(p.y) - static_cast<double>(pts[0].y);
                const double proj = rx * seg_t[0].x + ry * seg_t[0].y;
                const double perp = std::fabs(rx * seg_n[0].x + ry * seg_n[0].y);
                if (proj >= -static_cast<double>(r) && proj <= 0.0 &&
                    perp <= static_cast<double>(r)) {
                    return true;
                }
            }

            // End cap at pts[n - 1], outward tangent = +seg_t[seg_count - 1].
            const std::size_t last = seg_count - 1;
            if (opts.cap == LineCap::Round) {
                if (dist_sq_d(p, pts[n - 1]) <= r_sq)
                    return true;
            } else if (opts.cap == LineCap::Square) {
                const double rx = static_cast<double>(p.x) - static_cast<double>(pts[n - 1].x);
                const double ry = static_cast<double>(p.y) - static_cast<double>(pts[n - 1].y);
                const double proj = rx * seg_t[last].x + ry * seg_t[last].y;
                const double perp = std::fabs(rx * seg_n[last].x + ry * seg_n[last].y);
                if (proj >= 0.0 && proj <= static_cast<double>(r) &&
                    perp <= static_cast<double>(r)) {
                    return true;
                }
            }
        }

        // Joins at interior vertices (and all vertices of closed subpaths).
        const std::size_t join_start = sub.closed ? 0 : 1;
        const std::size_t join_end = sub.closed ? n : (n - 1);
        for (std::size_t i = join_start; i < join_end; ++i) {
            const std::size_t prev_seg = (i + seg_count - 1) % seg_count;
            const std::size_t next_seg = i % seg_count;
            const ImVec2 v = pts[i];
            const ImVec2 t0 = seg_t[prev_seg];
            const ImVec2 t1 = seg_t[next_seg];
            const float turn = t0.x * t1.y - t0.y * t1.x;
            const float cos_a = std::max(-1.0f, std::min(1.0f, dot2(t0, t1)));
            if (std::fabs(turn) < 1e-5f && cos_a > 0.0f)
                continue;

            if (opts.join == LineJoin::Round) {
                if (dist_sq_d(p, v) <= r_sq)
                    return true;
                continue;
            }

            const float outer_sign = (turn > 0.0f) ? -1.0f : 1.0f;
            const ImVec2 on0 = vec_mul(seg_n[prev_seg], outer_sign);
            const ImVec2 on1 = vec_mul(seg_n[next_seg], outer_sign);
            const float rf = static_cast<float>(r);
            if (std::isfinite(rf)) {
                const ImVec2 q0 = vec_add(v, vec_mul(on0, rf));
                const ImVec2 q1 = vec_add(v, vec_mul(on1, rf));

                if (opts.join == LineJoin::Miter && (1.0f + cos_a) > 1e-4f) {
                    const float miter_ratio = 1.0f / std::sqrt(0.5f * (1.0f + cos_a));
                    if (miter_ratio <= miter_limit) {
                        const ImVec2 miter_dir = vec_mul(vec_add(on0, on1), 1.0f / (1.0f + cos_a));
                        const ImVec2 m_pt = vec_add(v, vec_mul(miter_dir, rf));
                        if (is_finite_pt(m_pt.x, m_pt.y)) {
                            if (point_in_triangle_unoriented(p, v, q0, m_pt) ||
                                point_in_triangle_unoriented(p, v, m_pt, q1)) {
                                return true;
                            }
                            continue;
                        }
                    }
                }
                if (point_in_triangle_unoriented(p, v, q0, q1))
                    return true;
            }
            if (pad > 0.0f) {
                const ImVec2 b0 = vec_add(v, vec_mul(on0, half_w));
                const ImVec2 b1 = vec_add(v, vec_mul(on1, half_w));
                if (is_finite_pt(b0.x, b0.y) && is_finite_pt(b1.x, b1.y) &&
                    point_segment_dist_sq_d(p, b0, b1) <= pad_sq) {
                    return true;
                }
            }
        }
    }
    return false;
}

}  // namespace caliper_ui
