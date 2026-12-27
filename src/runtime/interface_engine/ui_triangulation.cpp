// Implements the triangulation of a filled path by ear clipping. The points stay in the order of the contour, and a list
// of the reflex points in 64 columns gives the points that a candidate ear must not contain.
#include "runtime/interface_engine/ui_triangulation.h"

#include "runtime/interface_engine/ui_plane_geometry.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace caliper_ui {
namespace {

inline bool point_on_polygon_boundary(
    ImVec2 p,
    const std::vector<ImVec2>& poly,
    double eps_sq = 1e-8) {
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (point_segment_dist_sq_d(p, poly[i], poly[(i + 1) % n]) <= eps_sq)
            return true;
    }
    return false;
}

inline bool point_in_triangle_cw(ImVec2 p, ImVec2 a, ImVec2 b, ImVec2 c, double eps = 1e-7) {
    return cross2d(a, b, p) >= -eps &&
           cross2d(b, c, p) >= -eps &&
           cross2d(c, a, p) >= -eps;
}

inline bool is_in_interior_cone_cw(ImVec2 p_prev, ImVec2 p_curr, ImVec2 p_next, ImVec2 target) {
    const double turn = cross2d(p_prev, p_curr, p_next);
    if (turn >= 0.0) {
        return cross2d(p_prev, p_curr, target) >= -1e-7 &&
               cross2d(p_curr, p_next, target) >= -1e-7;
    }
    return cross2d(p_prev, p_curr, target) > 1e-7 ||
           cross2d(p_curr, p_next, target) > 1e-7;
}

bool is_convex_cw(const std::vector<ImVec2>& poly) {
    const std::size_t n = poly.size();
    if (n < 3)
        return false;
    double total_turn = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const ImVec2& a = poly[(i + n - 1) % n];
        const ImVec2& b = poly[i];
        const ImVec2& c = poly[(i + 1) % n];
        const double abx = static_cast<double>(b.x) - static_cast<double>(a.x);
        const double aby = static_cast<double>(b.y) - static_cast<double>(a.y);
        const double bcx = static_cast<double>(c.x) - static_cast<double>(b.x);
        const double bcy = static_cast<double>(c.y) - static_cast<double>(b.y);
        if ((abx == 0.0 && aby == 0.0) || (bcx == 0.0 && bcy == 0.0))
            return false;
        const double cr = abx * bcy - aby * bcx;
        if (cr < -1e-6)
            return false;
        const double dp = abx * bcx + aby * bcy;
        if (cr <= 0.0 && dp < 0.0)
            return false;
        total_turn += std::atan2(cr, dp);
    }
    return total_turn > 0.0 && std::fabs(std::fabs(total_turn) - kTwoPiD) < 0.05;
}

}  // namespace

bool contour_inside_contour(const std::vector<ImVec2>& inner, const std::vector<ImVec2>& outer) {
    const std::size_t n = inner.size();
    if (n < 3 || outer.size() < 3)
        return false;
    constexpr double kBoundaryEpsSq = 1e-8;
    for (const ImVec2& p : inner) {
        if (!point_on_polygon_boundary(p, outer, kBoundaryEpsSq))
            return point_in_polygon_evenodd(p, outer);
    }
    for (std::size_t i = 0; i < n; ++i) {
        const ImVec2 mid = vec_mid(inner[i], inner[(i + 1) % n]);
        if (is_finite_pt(mid.x, mid.y) && !point_on_polygon_boundary(mid, outer, kBoundaryEpsSq))
            return point_in_polygon_evenodd(mid, outer);
    }
    // Every vertex and edge midpoint lies on outer's boundary (for example identical contours).
    double cx = 0.0;
    double cy = 0.0;
    for (const ImVec2& p : inner) {
        cx += static_cast<double>(p.x);
        cy += static_cast<double>(p.y);
    }
    const ImVec2 centroid(
        static_cast<float>(cx / static_cast<double>(n)),
        static_cast<float>(cy / static_cast<double>(n)));
    if (is_finite_pt(centroid.x, centroid.y) &&
        point_in_polygon_evenodd(centroid, inner) &&
        !point_on_polygon_boundary(centroid, inner, kBoundaryEpsSq) &&
        !point_on_polygon_boundary(centroid, outer, kBoundaryEpsSq)) {
        return point_in_polygon_evenodd(centroid, outer);
    }
    const double area2 = signed_area_2(inner);
    const double orient = (area2 >= 0.0) ? 1.0 : -1.0;
    for (std::size_t i = 0; i < n; ++i) {
        const ImVec2 a = inner[i];
        const ImVec2 b = inner[(i + 1) % n];
        const double dx = static_cast<double>(b.x) - static_cast<double>(a.x);
        const double dy = static_cast<double>(b.y) - static_cast<double>(a.y);
        const double len = std::sqrt(dx * dx + dy * dy);
        if (len <= 1e-9)
            continue;
        const double in_x = orient * (-dy / len);
        const double in_y = orient * (dx / len);
        const double mx = 0.5 * (static_cast<double>(a.x) + static_cast<double>(b.x));
        const double my = 0.5 * (static_cast<double>(a.y) + static_cast<double>(b.y));
        double best_t = std::numeric_limits<double>::infinity();
        for (std::size_t j = 0; j < n; ++j) {
            if (j == i)
                continue;
            const ImVec2 e0 = inner[j];
            const ImVec2 e1 = inner[(j + 1) % n];
            const double ex = static_cast<double>(e1.x) - static_cast<double>(e0.x);
            const double ey = static_cast<double>(e1.y) - static_cast<double>(e0.y);
            const double denom = in_x * ey - in_y * ex;
            if (std::fabs(denom) <= 1e-12)
                continue;
            const double rx = static_cast<double>(e0.x) - mx;
            const double ry = static_cast<double>(e0.y) - my;
            const double t = (rx * ey - ry * ex) / denom;
            const double u = (rx * in_y - ry * in_x) / denom;
            if (t > 1e-7 && u >= -1e-7 && u <= 1.0 + 1e-7 && t < best_t)
                best_t = t;
        }
        if (std::isfinite(best_t) && best_t > 1e-6) {
            const ImVec2 probe(
                static_cast<float>(mx + 0.5 * best_t * in_x),
                static_cast<float>(my + 0.5 * best_t * in_y));
            if (is_finite_pt(probe.x, probe.y) &&
                !point_on_polygon_boundary(probe, outer, kBoundaryEpsSq)) {
                return point_in_polygon_evenodd(probe, outer);
            }
        }
    }
    return point_in_polygon_evenodd(inner[0], outer);
}

std::vector<ImVec2> clean_contour_for_fill(const std::vector<ImVec2>& raw) {
    std::vector<ImVec2> pts;
    pts.reserve(raw.size());
    constexpr double kDupSq = 1e-10;
    for (const ImVec2& p : raw) {
        if (!is_finite_pt(p.x, p.y))
            continue;
        if (pts.empty() || dist_sq_d(pts.back(), p) > kDupSq)
            pts.push_back(p);
    }
    while (pts.size() >= 2 && dist_sq_d(pts.front(), pts.back()) <= kDupSq)
        pts.pop_back();
    if (pts.size() < 3)
        return {};

    // Remove consecutive duplicate vertices and strictly interior collinear vertices.
    bool changed = true;
    while (changed && pts.size() >= 3) {
        changed = false;
        std::vector<ImVec2> next;
        next.reserve(pts.size());
        const std::size_t n = pts.size();
        for (std::size_t i = 0; i < n; ++i) {
            const ImVec2& a = pts[(i + n - 1) % n];
            const ImVec2& b = pts[i];
            const ImVec2& c = pts[(i + 1) % n];
            if (!next.empty() && dist_sq_d(next.back(), b) <= kDupSq) {
                changed = true;
                continue;
            }
            const double abx = static_cast<double>(b.x) - static_cast<double>(a.x);
            const double aby = static_cast<double>(b.y) - static_cast<double>(a.y);
            const double bcx = static_cast<double>(c.x) - static_cast<double>(b.x);
            const double bcy = static_cast<double>(c.y) - static_cast<double>(b.y);
            const double len_ab = std::sqrt(abx * abx + aby * aby);
            const double len_bc = std::sqrt(bcx * bcx + bcy * bcy);
            const double cr = std::fabs(abx * bcy - aby * bcx);
            const double dp = abx * bcx + aby * bcy;
            if (len_ab > 0.0 && len_bc > 0.0 &&
                cr <= 1e-6 * len_ab * len_bc && dp > 0.0) {
                changed = true;
                continue;
            }
            next.push_back(b);
        }
        while (next.size() >= 2 && dist_sq_d(next.front(), next.back()) <= kDupSq) {
            next.pop_back();
            changed = true;
        }
        pts.swap(next);
    }
    if (pts.size() < 3)
        return {};
    const double area2 = signed_area_2(pts);
    if (!std::isfinite(area2) || std::fabs(area2) < 1e-12)
        return {};
    return pts;
}

bool bridge_hole_into_outer(std::vector<ImVec2>& outer, const std::vector<ImVec2>& hole) {
    const std::size_t n_outer = outer.size();
    const std::size_t n_hole = hole.size();
    if (n_outer < 3 || n_hole < 3)
        return false;

    // 1. Find rightmost vertex M of the hole (tie-break smallest y).
    std::size_t idx_m = 0;
    for (std::size_t i = 1; i < n_hole; ++i) {
        if (hole[i].x > hole[idx_m].x ||
            (hole[i].x == hole[idx_m].x && hole[i].y < hole[idx_m].y)) {
            idx_m = i;
        }
    }
    const ImVec2 m = hole[idx_m];

    // 2. Cast +x ray from M to find closest boundary intersection on outer.
    double best_ix = std::numeric_limits<double>::infinity();
    std::size_t best_edge = n_outer;
    int hit_vertex = -1;

    for (std::size_t i = 0; i < n_outer; ++i) {
        const std::size_t j = (i + 1) % n_outer;
        const ImVec2 a = outer[i];
        const ImVec2 b = outer[j];
        if ((a.y < m.y && b.y < m.y) || (a.y > m.y && b.y > m.y))
            continue;

        if (a.y == b.y) {
            if (a.y == m.y) {
                const double ax = a.x;
                const double bx = b.x;
                const double mx = m.x;
                if ((ax < mx - 1e-6 && bx > mx + 1e-6) ||
                    (bx < mx - 1e-6 && ax > mx + 1e-6)) {
                    if (mx < best_ix - 1e-6) {
                        best_ix = mx;
                        best_edge = i;
                        hit_vertex = -1;
                    }
                } else {
                    if (ax >= mx - 1e-6 && ax < best_ix - 1e-6) {
                        best_ix = ax;
                        best_edge = i;
                        hit_vertex = static_cast<int>(i);
                    }
                    if (bx >= mx - 1e-6 && bx < best_ix - 1e-6) {
                        best_ix = bx;
                        best_edge = i;
                        hit_vertex = static_cast<int>(j);
                    }
                }
            }
            continue;
        }

        const double t = (static_cast<double>(m.y) - a.y) / (static_cast<double>(b.y) - a.y);
        if (t < -1e-7 || t > 1.0 + 1e-7)
            continue;
        const double ix = static_cast<double>(a.x) + t * (static_cast<double>(b.x) - a.x);
        if (ix < static_cast<double>(m.x) - 1e-6)
            continue;

        int cand_v = -1;
        if (t <= 1e-6)
            cand_v = static_cast<int>(i);
        else if (t >= 1.0 - 1e-6)
            cand_v = static_cast<int>(j);

        if (ix < best_ix - 1e-6) {
            best_ix = ix;
            best_edge = i;
            hit_vertex = cand_v;
        } else if (std::fabs(ix - best_ix) <= 1e-6 && cand_v >= 0) {
            const std::size_t cv = static_cast<std::size_t>(cand_v);
            const ImVec2 vp = outer[(cv + n_outer - 1) % n_outer];
            const ImVec2 vn = outer[(cv + 1) % n_outer];
            if (is_in_interior_cone_cw(vp, outer[cv], vn, m)) {
                best_ix = ix;
                best_edge = i;
                hit_vertex = cand_v;
            }
        }
    }

    if (best_edge == n_outer)
        return false;

    auto choose_best_copy = [&](std::size_t idx) -> std::size_t {
        const ImVec2 target = outer[idx];
        const ImVec2 probe = (dist_sq_d(target, m) <= 1e-10)
            ? hole[(idx_m + 1) % n_hole]
            : m;
        for (std::size_t k = 0; k < n_outer; ++k) {
            if (dist_sq_d(outer[k], target) <= 1e-10) {
                const ImVec2 vp = outer[(k + n_outer - 1) % n_outer];
                const ImVec2 vn = outer[(k + 1) % n_outer];
                if (is_in_interior_cone_cw(vp, outer[k], vn, probe))
                    return k;
            }
        }
        return idx;
    };

    // Direct splice when rightmost hole vertex M lies strictly inside an outer edge.
    if (hit_vertex < 0 && std::fabs(best_ix - static_cast<double>(m.x)) <= 1e-6) {
        std::vector<ImVec2> merged;
        merged.reserve(n_outer + n_hole + 1);
        for (std::size_t i = 0; i <= best_edge; ++i)
            merged.push_back(outer[i]);
        for (std::size_t k = 0; k < n_hole; ++k)
            merged.push_back(hole[(idx_m + k) % n_hole]);
        merged.push_back(hole[idx_m]);
        for (std::size_t i = best_edge + 1; i < n_outer; ++i)
            merged.push_back(outer[i]);
        outer.swap(merged);
        return true;
    }

    std::size_t best_v = 0;
    if (hit_vertex >= 0) {
        best_v = choose_best_copy(static_cast<std::size_t>(hit_vertex));
    } else {
        const std::size_t i0 = best_edge;
        const std::size_t i1 = (best_edge + 1) % n_outer;
        const std::size_t idx_p = (outer[i0].x >= outer[i1].x) ? i0 : i1;
        const ImVec2 p_cand = outer[idx_p];
        const ImVec2 i_pt(static_cast<float>(best_ix), m.y);

        bool found_reflex = false;
        std::size_t best_reflex = idx_p;
        double best_tan = std::numeric_limits<double>::infinity();
        double best_d2 = std::numeric_limits<double>::infinity();

        for (std::size_t k = 0; k < n_outer; ++k) {
            if (k == idx_p)
                continue;
            const ImVec2 r = outer[k];
            if (static_cast<double>(r.x) < static_cast<double>(m.x) - 1e-6)
                continue;
            if (dist_sq_d(r, m) <= 1e-10 || dist_sq_d(r, p_cand) <= 1e-10)
                continue;
            const ImVec2 rp = outer[(k + n_outer - 1) % n_outer];
            const ImVec2 rn = outer[(k + 1) % n_outer];
            // Only reflex vertices can obstruct visibility inside triangle (M, I, P).
            if (cross2d(rp, r, rn) > 1e-7)
                continue;
            if (!point_in_triangle_unoriented(r, m, i_pt, p_cand, 1e-6))
                continue;
            if (!is_in_interior_cone_cw(rp, r, rn, m))
                continue;

            const double dx = std::max(1e-9, static_cast<double>(r.x) - m.x);
            const double dy = std::fabs(static_cast<double>(r.y) - m.y);
            const double tan_angle = dy / dx;
            const double d2 = dist_sq_d(m, r);
            if (!found_reflex || tan_angle < best_tan - 1e-9 ||
                (std::fabs(tan_angle - best_tan) <= 1e-9 && d2 < best_d2)) {
                found_reflex = true;
                best_reflex = k;
                best_tan = tan_angle;
                best_d2 = d2;
            }
        }
        best_v = choose_best_copy(found_reflex ? best_reflex : idx_p);
    }

    // 3. Splice hole into outer at (best_v, idx_m).
    std::vector<ImVec2> merged;
    merged.reserve(n_outer + n_hole + 2);
    if (dist_sq_d(outer[best_v], m) <= 1e-10) {
        for (std::size_t i = 0; i <= best_v; ++i)
            merged.push_back(outer[i]);
        for (std::size_t k = 1; k < n_hole; ++k)
            merged.push_back(hole[(idx_m + k) % n_hole]);
        for (std::size_t i = best_v; i < n_outer; ++i)
            merged.push_back(outer[i]);
    } else {
        for (std::size_t i = 0; i <= best_v; ++i)
            merged.push_back(outer[i]);
        for (std::size_t k = 0; k < n_hole; ++k)
            merged.push_back(hole[(idx_m + k) % n_hole]);
        merged.push_back(hole[idx_m]);
        for (std::size_t i = best_v; i < n_outer; ++i)
            merged.push_back(outer[i]);
    }
    outer.swap(merged);
    return true;
}

void triangulate_simple_cw(const std::vector<ImVec2>& poly, std::vector<TriIndex>& out_tris) {
    const std::size_t n = poly.size();
    if (n < 3)
        return;

    // Fast path for convex contours (rects, circles, ellipses).
    if (is_convex_cw(poly)) {
        out_tris.reserve(out_tris.size() + (n - 2));
        for (std::size_t i = 1; i + 1 < n; ++i) {
            if (cross2d(poly[0], poly[i], poly[i + 1]) > 1e-7)
                out_tris.push_back(TriIndex{0, i, i + 1});
        }
        return;
    }

    std::vector<int> prev(n);
    std::vector<int> next(n);
    std::vector<unsigned char> alive(n, 1);
    std::vector<unsigned char> is_reflex(n, 0);
    std::vector<unsigned char> is_dup(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        prev[i] = static_cast<int>((i + n - 1) % n);
        next[i] = static_cast<int>((i + 1) % n);
    }

    // Mark vertices that coincide with another vertex (such as hole bridge endpoints)
    // so ear validation always checks them even when locally convex.
    {
        std::vector<int> order(n);
        for (std::size_t i = 0; i < n; ++i)
            order[i] = static_cast<int>(i);
        std::sort(order.begin(), order.end(), [&](int u, int v) {
            if (poly[u].x != poly[v].x)
                return poly[u].x < poly[v].x;
            return poly[u].y < poly[v].y;
        });
        for (std::size_t i = 0; i < n; ++i) {
            const int u = order[i];
            const std::size_t j_end = std::min(n, i + 33u);
            for (std::size_t j = i + 1; j < j_end; ++j) {
                const int v = order[j];
                if (static_cast<double>(poly[v].x) - static_cast<double>(poly[u].x) > 1e-5)
                    break;
                if (poly[v].x == poly[u].x &&
                    static_cast<double>(poly[v].y) - static_cast<double>(poly[u].y) > 1e-5) {
                    break;
                }
                if (dist_sq_d(poly[u], poly[v]) <= 1e-10) {
                    is_dup[u] = 1;
                    is_dup[v] = 1;
                }
            }
        }
    }

    // Spatial X-bins over active reflex and coincident vertices.
    constexpr int kBins = 64;
    double poly_min_x = static_cast<double>(poly[0].x);
    double poly_max_x = poly_min_x;
    for (std::size_t i = 1; i < n; ++i) {
        const double x = static_cast<double>(poly[i].x);
        if (x < poly_min_x) poly_min_x = x;
        if (x > poly_max_x) poly_max_x = x;
    }
    const double x_span = poly_max_x - poly_min_x;
    auto x_to_bin = [&](double x) -> int {
        if (!(x_span > 0.0) || !std::isfinite(x_span))
            return 0;
        const double t = (x - poly_min_x) / x_span;
        if (!(t > 0.0))
            return 0;
        if (t >= 1.0)
            return kBins - 1;
        return static_cast<int>(t * static_cast<double>(kBins));
    };

    int bin_head[kBins];
    for (int b = 0; b < kBins; ++b)
        bin_head[b] = -1;
    std::vector<int> s_prev(n, -1);
    std::vector<int> s_next(n, -1);
    std::vector<int> s_bin(n, -1);
    std::vector<unsigned char> in_suspect(n, 0);

    auto suspect_add = [&](int v) {
        if (in_suspect[v])
            return;
        const int b = x_to_bin(static_cast<double>(poly[v].x));
        s_bin[v] = b;
        s_prev[v] = -1;
        s_next[v] = bin_head[b];
        if (bin_head[b] != -1)
            s_prev[bin_head[b]] = v;
        bin_head[b] = v;
        in_suspect[v] = 1;
    };

    auto suspect_remove = [&](int v) {
        if (!in_suspect[v])
            return;
        const int b = s_bin[v];
        const int sp = s_prev[v];
        const int sn = s_next[v];
        if (sp != -1)
            s_next[sp] = sn;
        else
            bin_head[b] = sn;
        if (sn != -1)
            s_prev[sn] = sp;
        s_prev[v] = -1;
        s_next[v] = -1;
        s_bin[v] = -1;
        in_suspect[v] = 0;
    };

    auto update_vertex_reflex = [&](int v) {
        if (!alive[v]) {
            is_reflex[v] = 0;
            suspect_remove(v);
            return;
        }
        const bool reflex = (cross2d(poly[prev[v]], poly[v], poly[next[v]]) <= 1e-7);
        is_reflex[v] = reflex ? 1 : 0;
        if (reflex || is_dup[v])
            suspect_add(v);
        else
            suspect_remove(v);
    };

    for (std::size_t i = 0; i < n; ++i)
        update_vertex_reflex(static_cast<int>(i));

    auto remove_node = [&](int idx, int& head, int& remaining) {
        const int p = prev[idx];
        const int nx = next[idx];
        next[p] = nx;
        prev[nx] = p;
        alive[idx] = 0;
        is_reflex[idx] = 0;
        suspect_remove(idx);
        if (head == idx)
            head = nx;
        --remaining;
        if (remaining >= 3) {
            update_vertex_reflex(p);
            update_vertex_reflex(nx);
        }
    };

    auto is_fold_node = [&](int v) -> bool {
        if (!alive[v])
            return false;
        const int ia = prev[v];
        const int ic = next[v];
        return dist_sq_d(poly[ia], poly[ic]) <= 1e-10 ||
               dist_sq_d(poly[ia], poly[v]) <= 1e-10 ||
               dist_sq_d(poly[v], poly[ic]) <= 1e-10;
    };

    std::vector<int> fold_stack;
    auto drain_folds = [&](int& head, int& remaining, int& curr) {
        while (!fold_stack.empty() && remaining > 3) {
            const int v = fold_stack.back();
            fold_stack.pop_back();
            if (!alive[v] || !is_fold_node(v))
                continue;
            const int p = prev[v];
            const int nx = next[v];
            remove_node(v, head, remaining);
            if (curr == v)
                curr = nx;
            fold_stack.push_back(p);
            fold_stack.push_back(nx);
        }
        fold_stack.clear();
    };

    const std::size_t max_probes = std::min<std::size_t>(n * 64u + 4096u, 500000u);
    std::size_t probes = 0;
    bool budget_exceeded = false;

    auto is_valid_ear = [&](int curr) -> bool {
        if (is_reflex[curr])
            return false;
        const int ia = prev[curr];
        const int ic = next[curr];
        const ImVec2 a = poly[ia];
        const ImVec2 b = poly[curr];
        const ImVec2 c = poly[ic];
        if (cross2d(a, b, c) <= 1e-7)
            return false;

        const double min_x = std::min(static_cast<double>(a.x),
                                      std::min(static_cast<double>(b.x), static_cast<double>(c.x))) - 1e-4;
        const double max_x = std::max(static_cast<double>(a.x),
                                      std::max(static_cast<double>(b.x), static_cast<double>(c.x))) + 1e-4;
        const double min_y = std::min(static_cast<double>(a.y),
                                      std::min(static_cast<double>(b.y), static_cast<double>(c.y))) - 1e-4;
        const double max_y = std::max(static_cast<double>(a.y),
                                      std::max(static_cast<double>(b.y), static_cast<double>(c.y))) + 1e-4;

        const int b0 = x_to_bin(min_x);
        const int b1 = x_to_bin(max_x);
        for (int bin = b0; bin <= b1; ++bin) {
            for (int p = bin_head[bin]; p != -1; p = s_next[p]) {
                if (p == ia || p == curr || p == ic)
                    continue;
                if (++probes > max_probes) {
                    budget_exceeded = true;
                    return false;
                }
                const ImVec2 pt = poly[p];
                const double ptx = static_cast<double>(pt.x);
                const double pty = static_cast<double>(pt.y);
                if (ptx < min_x || ptx > max_x || pty < min_y || pty > max_y)
                    continue;
                const bool same_a = dist_sq_d(pt, a) <= 1e-10;
                const bool same_b = dist_sq_d(pt, b) <= 1e-10;
                const bool same_c = dist_sq_d(pt, c) <= 1e-10;
                if (same_a) {
                    const ImVec2 pp = poly[prev[p]];
                    const ImVec2 pn = poly[next[p]];
                    if ((cross2d(c, a, pp) > 1e-6 && cross2d(a, b, pp) > 1e-6) ||
                        (cross2d(c, a, pn) > 1e-6 && cross2d(a, b, pn) > 1e-6)) {
                        return false;
                    }
                } else if (same_b) {
                    const ImVec2 pp = poly[prev[p]];
                    const ImVec2 pn = poly[next[p]];
                    if ((cross2d(a, b, pp) > 1e-6 && cross2d(b, c, pp) > 1e-6) ||
                        (cross2d(a, b, pn) > 1e-6 && cross2d(b, c, pn) > 1e-6) ||
                        (dist_sq_d(pp, c) <= 1e-10 && dist_sq_d(pn, a) <= 1e-10)) {
                        return false;
                    }
                } else if (same_c) {
                    const ImVec2 pp = poly[prev[p]];
                    const ImVec2 pn = poly[next[p]];
                    if ((cross2d(b, c, pp) > 1e-6 && cross2d(c, a, pp) > 1e-6) ||
                        (cross2d(b, c, pn) > 1e-6 && cross2d(c, a, pn) > 1e-6)) {
                        return false;
                    }
                } else {
                    if (point_in_triangle_cw(pt, a, b, c, 1e-6))
                        return false;
                }
            }
        }
        return true;
    };

    int head = 0;
    int remaining = static_cast<int>(n);
    int curr = head;

    for (std::size_t i = 0; i < n; ++i) {
        if (is_fold_node(static_cast<int>(i)))
            fold_stack.push_back(static_cast<int>(i));
    }
    drain_folds(head, remaining, curr);

    int guard = 0;
    const int max_steps = remaining * 3 + 16;

    while (remaining > 3 && !budget_exceeded) {
        bool clipped = false;
        int iter = curr;
        for (int k = 0; k < remaining; ++k) {
            if (++probes > max_probes) {
                budget_exceeded = true;
                break;
            }
            if (is_valid_ear(iter)) {
                const int ia = prev[iter];
                const int ic = next[iter];
                out_tris.push_back(TriIndex{
                    static_cast<std::size_t>(ia),
                    static_cast<std::size_t>(iter),
                    static_cast<std::size_t>(ic),
                });
                remove_node(iter, head, remaining);
                curr = ic;
                fold_stack.push_back(ia);
                fold_stack.push_back(ic);
                drain_folds(head, remaining, curr);
                clipped = true;
                break;
            }
            if (budget_exceeded)
                break;
            iter = next[iter];
        }

        if (budget_exceeded)
            break;

        if (clipped) {
            if (++guard > max_steps)
                break;
            continue;
        }

        // Pass 1: prune degenerate zero-area / folded vertices (e.g. collinear or a == c).
        bool pruned = false;
        iter = head;
        for (int k = 0; k < remaining; ++k) {
            if (++probes > max_probes) {
                budget_exceeded = true;
                break;
            }
            const int ia = prev[iter];
            const int ic = next[iter];
            if (dist_sq_d(poly[ia], poly[ic]) <= 1e-10 ||
                dist_sq_d(poly[ia], poly[iter]) <= 1e-10 ||
                dist_sq_d(poly[iter], poly[ic]) <= 1e-10 ||
                std::fabs(cross2d(poly[ia], poly[iter], poly[ic])) <= 1e-7) {
                const int nxt = next[iter];
                remove_node(iter, head, remaining);
                curr = nxt;
                fold_stack.push_back(ia);
                fold_stack.push_back(ic);
                drain_folds(head, remaining, curr);
                pruned = true;
                break;
            }
            iter = next[iter];
        }
        if (budget_exceeded)
            break;
        if (pruned)
            continue;

        // Pass 2: fallback on self-intersecting / near-degenerate input — pick sharpest convex tip.
        int best_node = -1;
        double best_area = std::numeric_limits<double>::infinity();
        iter = head;
        for (int k = 0; k < remaining; ++k) {
            if (++probes > max_probes) {
                budget_exceeded = true;
                break;
            }
            const int ia = prev[iter];
            const int ic = next[iter];
            const double area = cross2d(poly[ia], poly[iter], poly[ic]);
            if (area > 0.0 && area < best_area) {
                best_area = area;
                best_node = iter;
            }
            iter = next[iter];
        }
        if (budget_exceeded)
            break;
        if (best_node < 0)
            best_node = head;
        const int ia = prev[best_node];
        const int ic = next[best_node];
        if (cross2d(poly[ia], poly[best_node], poly[ic]) > 1e-7) {
            out_tris.push_back(TriIndex{
                static_cast<std::size_t>(ia),
                static_cast<std::size_t>(best_node),
                static_cast<std::size_t>(ic),
            });
        }
        remove_node(best_node, head, remaining);
        curr = ic;
        fold_stack.push_back(ia);
        fold_stack.push_back(ic);
        drain_folds(head, remaining, curr);
    }

    if (budget_exceeded && remaining > 3) {
        // Bounded O(n) fan fallback when probe budget is exhausted on pathological contours.
        const int anchor = head;
        int a = next[anchor];
        int b = next[a];
        while (b != anchor) {
            if (cross2d(poly[anchor], poly[a], poly[b]) > 1e-7) {
                out_tris.push_back(TriIndex{
                    static_cast<std::size_t>(anchor),
                    static_cast<std::size_t>(a),
                    static_cast<std::size_t>(b),
                });
            }
            a = b;
            b = next[b];
        }
        return;
    }

    if (remaining == 3) {
        const int a = head;
        const int b = next[a];
        const int c = next[b];
        if (cross2d(poly[a], poly[b], poly[c]) > 1e-7) {
            out_tris.push_back(TriIndex{
                static_cast<std::size_t>(a),
                static_cast<std::size_t>(b),
                static_cast<std::size_t>(c),
            });
        }
    }
}

}  // namespace caliper_ui
