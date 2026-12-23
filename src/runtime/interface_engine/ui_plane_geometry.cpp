// Implements the plane geometry of the vector components.
#include "runtime/interface_engine/ui_plane_geometry.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace caliper_ui {

bool is_finite_pt(float x, float y) {
    return std::isfinite(x) && std::isfinite(y);
}

double point_segment_dist_sq_d(ImVec2 p, ImVec2 a, ImVec2 b) {
    const double vx = static_cast<double>(b.x) - static_cast<double>(a.x);
    const double vy = static_cast<double>(b.y) - static_cast<double>(a.y);
    const double len_sq = vx * vx + vy * vy;
    if (len_sq <= 1e-18)
        return dist_sq_d(p, a);
    double t = ((static_cast<double>(p.x) - static_cast<double>(a.x)) * vx +
                (static_cast<double>(p.y) - static_cast<double>(a.y)) * vy) /
               len_sq;
    t = std::max(0.0, std::min(1.0, t));
    const double proj_x = static_cast<double>(a.x) + t * vx;
    const double proj_y = static_cast<double>(a.y) + t * vy;
    const double dx = static_cast<double>(p.x) - proj_x;
    const double dy = static_cast<double>(p.y) - proj_y;
    return dx * dx + dy * dy;
}

bool point_in_triangle_unoriented(ImVec2 p, ImVec2 a, ImVec2 b, ImVec2 c, double eps) {
    if (!is_finite_pt(p.x, p.y) || !is_finite_pt(a.x, a.y) ||
        !is_finite_pt(b.x, b.y) || !is_finite_pt(c.x, c.y)) {
        return false;
    }
    const double px = static_cast<double>(p.x);
    const double py = static_cast<double>(p.y);
    const double ax = static_cast<double>(a.x);
    const double ay = static_cast<double>(a.y);
    const double bx = static_cast<double>(b.x);
    const double by = static_cast<double>(b.y);
    const double cx = static_cast<double>(c.x);
    const double cy = static_cast<double>(c.y);
    const double min_x = std::min(ax, std::min(bx, cx)) - eps;
    const double max_x = std::max(ax, std::max(bx, cx)) + eps;
    const double min_y = std::min(ay, std::min(by, cy)) - eps;
    const double max_y = std::max(ay, std::max(by, cy)) + eps;
    if (px < min_x || px > max_x || py < min_y || py > max_y)
        return false;
    const double area2 = cross2d(a, b, c);
    if (!std::isfinite(area2) || std::fabs(area2) <= eps)
        return false;
    const double c1 = cross2d(a, b, p);
    const double c2 = cross2d(b, c, p);
    const double c3 = cross2d(c, a, p);
    const bool has_neg = (c1 < -eps) || (c2 < -eps) || (c3 < -eps);
    const bool has_pos = (c1 > eps) || (c2 > eps) || (c3 > eps);
    return !(has_neg && has_pos);
}

bool point_in_polygon_evenodd(ImVec2 p, const std::vector<ImVec2>& poly) {
    const std::size_t n = poly.size();
    if (n < 3)
        return false;
    bool inside = false;
    for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
        const ImVec2& a = poly[j];
        const ImVec2& b = poly[i];
        if ((a.y > p.y) != (b.y > p.y)) {
            const double x_int = static_cast<double>(a.x) +
                                 (static_cast<double>(p.y) - a.y) *
                                     (static_cast<double>(b.x) - a.x) /
                                     (static_cast<double>(b.y) - a.y);
            if (static_cast<double>(p.x) < x_int)
                inside = !inside;
        }
    }
    return inside;
}

double signed_area_2(const std::vector<ImVec2>& poly) {
    const std::size_t n = poly.size();
    if (n < 3)
        return 0.0;
    const double ox = static_cast<double>(poly[0].x);
    const double oy = static_cast<double>(poly[0].y);
    double area = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const ImVec2& p0 = poly[i];
        const ImVec2& p1 = poly[(i + 1) % n];
        const double x0 = static_cast<double>(p0.x) - ox;
        const double y0 = static_cast<double>(p0.y) - oy;
        const double x1 = static_cast<double>(p1.x) - ox;
        const double y1 = static_cast<double>(p1.y) - oy;
        area += x0 * y1 - x1 * y0;
    }
    return area;
}

}  // namespace caliper_ui
