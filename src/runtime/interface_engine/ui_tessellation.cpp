// Implements the tessellation of a fill and of a stroke.
#include "runtime/interface_engine/ui_tessellation.h"

#include "runtime/interface_engine/ui_plane_geometry.h"
#include "runtime/interface_engine/ui_triangulation.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>

namespace caliper_ui {
namespace {

ImU32 color_transparent(ImU32 color) {
    return color & ~IM_COL32_A_MASK;
}

// The steps of a round cap or a round join. 64 steps keep the tolerance on a half circle up to a radius of 1,160 pixels. A
// wider stroke has the same 64 steps, thus one cap cannot fill a batch.
int compute_round_steps(double radius, float abs_angle) {
    if (!std::isfinite(abs_angle) || abs_angle <= 1e-4f)
        return 1;
    if (!std::isfinite(radius))
        return 64;
    const double r = std::max(1.0, radius);
    const double abs_angle_d = static_cast<double>(abs_angle);
    double max_step = kQuarterPiD;
    if (r > static_cast<double>(kFlatnessTolPx)) {
        const double ratio = static_cast<double>(kFlatnessTolPx) / r;
        const double cos_val = std::max(-1.0, std::min(1.0, 1.0 - ratio));
        double dtheta = 2.0 * std::acos(cos_val);
        if (dtheta <= 0.0) {
            const double half_sin = std::min(1.0, std::sqrt(0.5 * ratio));
            dtheta = 4.0 * std::asin(half_sin);
        }
        if (std::isfinite(dtheta) && dtheta > 0.0)
            max_step = std::min(max_step, dtheta);
    }
    const double steps_d = std::ceil(abs_angle_d / max_step);
    const int steps = (std::isfinite(steps_d) && steps_d < 64.0) ? static_cast<int>(steps_d) : 64;
    return std::max(2, std::min(64, steps));
}

ImVec2 rotate_vec(ImVec2 v, float angle) {
    const float cs = std::cos(angle);
    const float sn = std::sin(angle);
    return ImVec2(v.x * cs - v.y * sn, v.x * sn + v.y * cs);
}

}  // namespace

void tessellate_fill(
    const std::vector<Subpath>& paths,
    ImU32 color,
    const FillOptions& opts,
    TriangleBatch& batch) {
    if ((color & IM_COL32_A_MASK) == 0)
        return;

    struct ContourInfo {
        std::vector<ImVec2> pts;
        double abs_area = 0.0;
        int orig_wind = 1;
        bool is_outer = false;
        bool is_hole = false;
        int parent_outer = -1;
    };

    std::vector<ContourInfo> contours;
    contours.reserve(paths.size());
    for (const Subpath& sub : paths) {
        std::vector<ImVec2> cleaned = clean_contour_for_fill(sub.points);
        if (cleaned.size() < 3)
            continue;
        const double area2 = signed_area_2(cleaned);
        if (!std::isfinite(area2) || std::fabs(area2) < 1e-12)
            continue;
        ContourInfo ci;
        ci.pts = std::move(cleaned);
        ci.abs_area = std::fabs(area2);
        ci.orig_wind = (area2 > 0.0) ? 1 : -1;
        contours.push_back(std::move(ci));
    }
    if (contours.empty())
        return;

    const std::size_t k = contours.size();
    std::vector<std::vector<std::size_t>> enclosing(k);
    for (std::size_t i = 0; i < k; ++i) {
        for (std::size_t j = 0; j < k; ++j) {
            if (i == j)
                continue;
            const bool j_larger_or_earlier =
                (contours[j].abs_area > contours[i].abs_area) ||
                (contours[j].abs_area == contours[i].abs_area && j < i);
            if (!j_larger_or_earlier)
                continue;
            if (contour_inside_contour(contours[i].pts, contours[j].pts))
                enclosing[i].push_back(j);
        }
    }

    // First classify which contours are OUTER.
    for (std::size_t i = 0; i < k; ++i) {
        if (opts.rule == FillRule::EvenOdd) {
            contours[i].is_outer = ((enclosing[i].size() % 2) == 0);
            contours[i].is_hole = !contours[i].is_outer;
        } else {
            int ambient_w = 0;
            for (std::size_t p : enclosing[i])
                ambient_w += contours[p].orig_wind;
            const int inside_w = ambient_w + contours[i].orig_wind;
            contours[i].is_outer = (ambient_w == 0 && inside_w != 0);
            contours[i].is_hole = (ambient_w != 0 && inside_w == 0);
        }
    }

    // Attach each hole to its smallest enclosing OUTER contour (tie-break lowest index).
    for (std::size_t i = 0; i < k; ++i) {
        if (!contours[i].is_hole)
            continue;
        double best_area = std::numeric_limits<double>::infinity();
        int best_parent = -1;
        for (std::size_t p : enclosing[i]) {
            if (contours[p].is_outer &&
                (contours[p].abs_area < best_area ||
                 (contours[p].abs_area == best_area &&
                  (best_parent < 0 || static_cast<int>(p) < best_parent)))) {
                best_area = contours[p].abs_area;
                best_parent = static_cast<int>(p);
            }
        }
        contours[i].parent_outer = best_parent;
    }

    const ImVec2 uv = batch.white_uv();
    const ImU32 col_trans = color_transparent(color);
    const float aa = opts.anti_aliased ? batch.fringe_scale() : 0.0f;

    auto emit_contour_aa_fringe = [&](const std::vector<ImVec2>& ring) {
        if (aa <= 0.0f || ring.size() < 3)
            return;
        const std::size_t rn = ring.size();
        std::vector<ImVec2> edge_n(rn);
        for (std::size_t i = 0; i < rn; ++i) {
            const ImVec2& a = ring[i];
            const ImVec2& b = ring[(i + 1) % rn];
            const double dx = static_cast<double>(b.x) - static_cast<double>(a.x);
            const double dy = static_cast<double>(b.y) - static_cast<double>(a.y);
            const double len = std::sqrt(dx * dx + dy * dy);
            if (len > 1e-12) {
                // Outward normal (t.y, -t.x) points outside CW outer and inside CCW hole.
                edge_n[i] = ImVec2(static_cast<float>(dy / len), static_cast<float>(-dx / len));
            } else {
                edge_n[i] = ImVec2(0.0f, 0.0f);
            }
        }
        std::vector<ImVec2> outer_pts(rn);
        for (std::size_t i = 0; i < rn; ++i) {
            const ImVec2 n0 = edge_n[(i + rn - 1) % rn];
            const ImVec2 n1 = edge_n[i];
            ImVec2 dm(0.5f * (n0.x + n1.x), 0.5f * (n0.y + n1.y));
            const float d2 = dm.x * dm.x + dm.y * dm.y;
            if (d2 > 1e-6f) {
                const float scale_inv = std::min(4.0f / std::sqrt(d2), 1.0f / d2);
                dm = vec_mul(dm, scale_inv * aa);
            } else {
                dm = vec_mul(n1, aa);
            }
            const ImVec2 candidate = vec_add(ring[i], dm);
            outer_pts[i] = is_finite_pt(candidate.x, candidate.y) ? candidate : ring[i];
        }
        for (std::size_t i = 0; i < rn; ++i) {
            const std::size_t j = (i + 1) % rn;
            batch.push_quad(ring[i], color, ring[j], color, outer_pts[j], col_trans, outer_pts[i], col_trans, uv);
        }
    };

    std::vector<TriIndex> tris;
    for (std::size_t i = 0; i < k; ++i) {
        if (!contours[i].is_outer)
            continue;

        std::vector<ImVec2> outer_ring = contours[i].pts;
        if (signed_area_2(outer_ring) < 0.0)
            std::reverse(outer_ring.begin(), outer_ring.end());

        // Collect all holes owned by outer contour i.
        struct HoleItem {
            std::vector<ImVec2> ring;
            float max_x = -std::numeric_limits<float>::infinity();
            float min_y = std::numeric_limits<float>::infinity();
        };
        std::vector<HoleItem> holes;
        for (std::size_t h = 0; h < k; ++h) {
            if (contours[h].is_hole && contours[h].parent_outer == static_cast<int>(i)) {
                HoleItem hi;
                hi.ring = contours[h].pts;
                if (signed_area_2(hi.ring) > 0.0)
                    std::reverse(hi.ring.begin(), hi.ring.end());
                for (const ImVec2& pt : hi.ring) {
                    hi.max_x = std::max(hi.max_x, pt.x);
                    hi.min_y = std::min(hi.min_y, pt.y);
                }
                holes.push_back(std::move(hi));
            }
        }

        // Bridge holes from rightmost to leftmost into outer_ring, skipping any failed bridge.
        std::sort(holes.begin(), holes.end(), [](const HoleItem& a, const HoleItem& b) {
            if (a.max_x != b.max_x)
                return a.max_x > b.max_x;
            return a.min_y < b.min_y;
        });
        std::vector<ImVec2> merged = outer_ring;
        std::vector<const HoleItem*> bridged_holes;
        bridged_holes.reserve(holes.size());
        for (const HoleItem& hi : holes) {
            std::vector<ImVec2> candidate = merged;
            if (bridge_hole_into_outer(candidate, hi.ring)) {
                merged.swap(candidate);
                bridged_holes.push_back(&hi);
            }
        }

        // Emit AA fringe along original un-bridged outer and successfully bridged hole contours.
        if (aa > 0.0f) {
            emit_contour_aa_fringe(outer_ring);
            for (const HoleItem* hi : bridged_holes)
                emit_contour_aa_fringe(hi->ring);
        }

        tris.clear();
        triangulate_simple_cw(merged, tris);
        for (const TriIndex& t : tris)
            batch.push_tri(merged[t.i0], color, merged[t.i1], color, merged[t.i2], color, uv);
    }

    batch.flush();
}

void tessellate_stroke(
    const std::vector<Subpath>& paths,
    ImU32 color,
    float width,
    const StrokeOptions& opts,
    bool close_polygons,
    TriangleBatch& batch) {
    if ((color & IM_COL32_A_MASK) == 0 || !std::isfinite(width) || width <= 0.0f)
        return;

    const float half_w = 0.5f * width;
    const float aa = opts.anti_aliased ? batch.fringe_scale() : 0.0f;
    const float r_in = std::max(0.0f, half_w - 0.5f * aa);
    const float r_out = half_w + 0.5f * aa;
    if (!std::isfinite(r_in) || !std::isfinite(r_out))
        return;
    const float miter_limit = std::isfinite(opts.miter_limit)
        ? std::max(1.0f, opts.miter_limit)
        : 4.0f;
    const ImU32 col_trans = color_transparent(color);
    const ImVec2 uv = batch.white_uv();

    // The edges of a stroke at one point, left and right of its direction: of the solid color, and of the transparent edge.
    struct CrossSection {
        ImVec2 left_in, right_in, left_out, right_out;
    };

    auto emit_round_fan = [&](ImVec2 center, ImVec2 pivot, ImVec2 dir0, float sweep_angle) {
        if (!is_finite_pt(center.x, center.y) || !is_finite_pt(pivot.x, pivot.y))
            return;
        const int steps = compute_round_steps(r_out, std::fabs(sweep_angle));
        ImVec2 prev_dir = dir0;
        ImVec2 prev_in = vec_add(center, vec_mul(prev_dir, r_in));
        ImVec2 prev_out = vec_add(center, vec_mul(prev_dir, r_out));

        if (r_in > 0.0f && dist_sq_d(pivot, center) > 1e-8) {
            const ImVec2 end_dir = rotate_vec(dir0, sweep_angle);
            const ImVec2 end_in = vec_add(center, vec_mul(end_dir, r_in));
            if (is_finite_pt(prev_in.x, prev_in.y))
                batch.push_tri(pivot, color, center, color, prev_in, color, uv);
            if (is_finite_pt(end_in.x, end_in.y))
                batch.push_tri(pivot, color, end_in, color, center, color, uv);
        }

        for (int s = 1; s <= steps; ++s) {
            const float a = sweep_angle * (static_cast<float>(s) / static_cast<float>(steps));
            const ImVec2 cur_dir = rotate_vec(dir0, a);
            const ImVec2 cur_in = vec_add(center, vec_mul(cur_dir, r_in));
            const ImVec2 cur_out = vec_add(center, vec_mul(cur_dir, r_out));
            if (r_in > 0.0f && is_finite_pt(prev_in.x, prev_in.y) && is_finite_pt(cur_in.x, cur_in.y))
                batch.push_tri(center, color, prev_in, color, cur_in, color, uv);
            if (aa > 0.0f && is_finite_pt(prev_out.x, prev_out.y) && is_finite_pt(cur_out.x, cur_out.y)) {
                if (r_in > 0.0f && is_finite_pt(prev_in.x, prev_in.y) && is_finite_pt(cur_in.x, cur_in.y)) {
                    batch.push_quad(
                        prev_in, color, cur_in, color,
                        cur_out, col_trans, prev_out, col_trans, uv);
                } else {
                    batch.push_tri(center, color, prev_out, col_trans, cur_out, col_trans, uv);
                }
            }
            prev_dir = cur_dir;
            prev_in = cur_in;
            prev_out = cur_out;
        }
    };

    auto emit_flat_aa_cap = [&](ImVec2 p_core, ImVec2 p_aa, ImVec2 n) {
        if (aa <= 0.0f || !is_finite_pt(p_core.x, p_core.y) || !is_finite_pt(p_aa.x, p_aa.y))
            return;
        const ImVec2 cl = vec_add(p_core, vec_mul(n, r_in));
        const ImVec2 cr = vec_sub(p_core, vec_mul(n, r_in));
        const ImVec2 al = vec_add(p_core, vec_mul(n, r_out));
        const ImVec2 ar = vec_sub(p_core, vec_mul(n, r_out));
        const ImVec2 el = vec_add(p_aa, vec_mul(n, r_out));
        const ImVec2 er = vec_sub(p_aa, vec_mul(n, r_out));
        if (!is_finite_pt(cl.x, cl.y) || !is_finite_pt(cr.x, cr.y) ||
            !is_finite_pt(al.x, al.y) || !is_finite_pt(ar.x, ar.y) ||
            !is_finite_pt(el.x, el.y) || !is_finite_pt(er.x, er.y)) {
            return;
        }
        if (r_in > 0.0f) {
            batch.push_quad(cl, color, cr, color, er, col_trans, el, col_trans, uv);
            batch.push_tri(cl, color, al, col_trans, el, col_trans, uv);
            batch.push_tri(cr, color, er, col_trans, ar, col_trans, uv);
        } else {
            batch.push_tri(p_core, color, al, col_trans, el, col_trans, uv);
            batch.push_tri(p_core, color, el, col_trans, er, col_trans, uv);
            batch.push_tri(p_core, color, er, col_trans, ar, col_trans, uv);
        }
    };

    // The cap of a line that ends at `end`. `outward` points along the line and away from it, and `n` is the normal of the
    // segment. The segment starts or stops at the returned points.
    auto emit_cap = [&](ImVec2 end, ImVec2 outward, ImVec2 n, float segment_length) {
        ImVec2 p_core = end;
        if (opts.cap == LineCap::Butt) {
            const float inset = std::min(0.5f * aa, 0.25f * segment_length);
            p_core = vec_sub(end, vec_mul(outward, inset));
            emit_flat_aa_cap(p_core, vec_add(end, vec_mul(outward, 0.5f * aa)), n);
        } else if (opts.cap == LineCap::Square) {
            p_core = vec_add(end, vec_mul(outward, r_in));
            emit_flat_aa_cap(p_core, vec_add(end, vec_mul(outward, r_out)), n);
        } else if (opts.cap == LineCap::Round) {
            emit_round_fan(end, end, ImVec2(outward.y, -outward.x), kPi);
        }
        return CrossSection{
            vec_add(p_core, vec_mul(n, r_in)), vec_sub(p_core, vec_mul(n, r_in)),
            vec_add(p_core, vec_mul(n, r_out)), vec_sub(p_core, vec_mul(n, r_out))};
    };

    for (const Subpath& sub : paths) {
        std::vector<ImVec2> pts;
        pts.reserve(sub.points.size());
        for (const ImVec2& pt : sub.points) {
            if (!is_finite_pt(pt.x, pt.y))
                continue;
            if (pts.empty() || dist_sq_d(pts.back(), pt) > 1e-8)
                pts.push_back(pt);
        }
        const bool is_closed = sub.closed || (close_polygons && sub.points.size() >= 3);
        if (is_closed && pts.size() >= 2 && dist_sq_d(pts.front(), pts.back()) <= 1e-8)
            pts.pop_back();

        const std::size_t n = pts.size();
        if (n == 0)
            continue;

        // Zero-length single-point subpath: draw dot for Round/Square caps.
        if (n == 1) {
            const ImVec2 c = pts[0];
            if (opts.cap == LineCap::Round) {
                emit_round_fan(c, c, ImVec2(1.0f, 0.0f), kTwoPi);
            } else if (opts.cap == LineCap::Square) {
                const ImVec2 p0(c.x - r_in, c.y - r_in);
                const ImVec2 p1(c.x + r_in, c.y - r_in);
                const ImVec2 p2(c.x + r_in, c.y + r_in);
                const ImVec2 p3(c.x - r_in, c.y + r_in);
                if (r_in > 0.0f)
                    batch.push_quad(p0, color, p1, color, p2, color, p3, color, uv);
                if (aa > 0.0f) {
                    const ImVec2 q0(c.x - r_out, c.y - r_out);
                    const ImVec2 q1(c.x + r_out, c.y - r_out);
                    const ImVec2 q2(c.x + r_out, c.y + r_out);
                    const ImVec2 q3(c.x - r_out, c.y + r_out);
                    batch.push_quad(p0, color, p1, color, q1, col_trans, q0, col_trans, uv);
                    batch.push_quad(p1, color, p2, color, q2, col_trans, q1, col_trans, uv);
                    batch.push_quad(p2, color, p3, color, q3, col_trans, q2, col_trans, uv);
                    batch.push_quad(p3, color, p0, color, q0, col_trans, q3, col_trans, uv);
                }
            }
            continue;
        }

        const std::size_t seg_count = is_closed ? n : (n - 1);
        std::vector<ImVec2> seg_t(seg_count);
        std::vector<ImVec2> seg_n(seg_count);
        std::vector<float> seg_len(seg_count);
        for (std::size_t i = 0; i < seg_count; ++i) {
            const ImVec2& a = pts[i];
            const ImVec2& b = pts[(i + 1) % n];
            const double dx = static_cast<double>(b.x) - static_cast<double>(a.x);
            const double dy = static_cast<double>(b.y) - static_cast<double>(a.y);
            const double len_d = std::sqrt(dx * dx + dy * dy);
            seg_len[i] = static_cast<float>(
                std::min(len_d, static_cast<double>(std::numeric_limits<float>::max())));
            seg_t[i] = (len_d > 1e-9)
                ? ImVec2(static_cast<float>(dx / len_d), static_cast<float>(dy / len_d))
                : ImVec2(1.0f, 0.0f);
            seg_n[i] = ImVec2(-seg_t[i].y, seg_t[i].x);
        }

        // Where the segment that arrives at a point ends, and where the segment that departs from it starts.
        struct VertexAnchors {
            CrossSection arr, dep;
        };
        std::vector<VertexAnchors> anchors(n);

        if (!is_closed) {
            const std::size_t last = seg_count - 1;
            anchors[0].dep = emit_cap(pts[0], vec_mul(seg_t[0], -1.0f), seg_n[0], seg_len[0]);
            anchors[n - 1].arr = emit_cap(pts[n - 1], seg_t[last], seg_n[last], seg_len[last]);
        }

        // Compute interior joins (and all joins for closed subpaths).
        const std::size_t j_begin = is_closed ? 0 : 1;
        const std::size_t j_end = is_closed ? n : (n - 1);
        for (std::size_t i = j_begin; i < j_end; ++i) {
            const std::size_t prev_s = (i + seg_count - 1) % seg_count;
            const std::size_t next_s = i % seg_count;
            const ImVec2 v = pts[i];
            const ImVec2 t0 = seg_t[prev_s];
            const ImVec2 t1 = seg_t[next_s];
            const ImVec2 n0 = seg_n[prev_s];
            const ImVec2 n1 = seg_n[next_s];
            const float turn = t0.x * t1.y - t0.y * t1.x;
            const float cos_a = std::max(-1.0f, std::min(1.0f, dot2(t0, t1)));

            // Nearly collinear straight continuation.
            if (std::fabs(turn) < 1e-5f && cos_a > 0.0f) {
                ImVec2 nm = vec_add(n0, n1);
                const float nl = std::sqrt(nm.x * nm.x + nm.y * nm.y);
                nm = (nl > 1e-6f) ? vec_mul(nm, 1.0f / nl) : n0;
                anchors[i].arr.left_in = anchors[i].dep.left_in = vec_add(v, vec_mul(nm, r_in));
                anchors[i].arr.right_in = anchors[i].dep.right_in = vec_sub(v, vec_mul(nm, r_in));
                anchors[i].arr.left_out = anchors[i].dep.left_out = vec_add(v, vec_mul(nm, r_out));
                anchors[i].arr.right_out = anchors[i].dep.right_out = vec_sub(v, vec_mul(nm, r_out));
                continue;
            }

            const float outer_sign = (turn > 0.0f) ? -1.0f : 1.0f;
            const float inner_sign = -outer_sign;
            const ImVec2 on0 = vec_mul(n0, outer_sign);
            const ImVec2 on1 = vec_mul(n1, outer_sign);
            const ImVec2 in0 = vec_mul(n0, inner_sign);
            const ImVec2 in1 = vec_mul(n1, inner_sign);

            const float one_plus_cos = 1.0f + cos_a;
            const bool can_miter_math = (one_plus_cos > 1e-4f);
            const float miter_ratio = can_miter_math
                ? (1.0f / std::sqrt(0.5f * one_plus_cos))
                : std::numeric_limits<float>::infinity();

            // Inner side: single shared miter vertex if it stays finite and within both segment lengths.
            ImVec2 arr_in_core, dep_in_core, arr_in_aa, dep_in_aa;
            ImVec2 pivot = v;
            bool inner_miter_ok = false;
            if (can_miter_math) {
                const double d_miter = static_cast<double>(r_out) *
                    std::sqrt(std::max(0.0, (1.0 - static_cast<double>(cos_a)) / static_cast<double>(one_plus_cos)));
                if (std::isfinite(d_miter) &&
                    d_miter < 0.5 * static_cast<double>(std::min(seg_len[prev_s], seg_len[next_s]))) {
                    const ImVec2 inner_miter = vec_mul(vec_add(in0, in1), 1.0f / one_plus_cos);
                    const ImVec2 cand_core = vec_add(v, vec_mul(inner_miter, r_in));
                    const ImVec2 cand_aa = vec_add(v, vec_mul(inner_miter, r_out));
                    if (is_finite_pt(cand_core.x, cand_core.y) &&
                        is_finite_pt(cand_aa.x, cand_aa.y)) {
                        arr_in_core = dep_in_core = cand_core;
                        arr_in_aa = dep_in_aa = cand_aa;
                        pivot = arr_in_core;
                        inner_miter_ok = true;
                    }
                }
            }
            if (!inner_miter_ok) {
                arr_in_core = vec_add(v, vec_mul(in0, r_in));
                arr_in_aa = vec_add(v, vec_mul(in0, r_out));
                dep_in_core = vec_add(v, vec_mul(in1, r_in));
                dep_in_aa = vec_add(v, vec_mul(in1, r_out));
                pivot = v;
            }

            // Outer side: Miter (falling back to Bevel on overflow), Bevel, or Round.
            ImVec2 arr_out_core, dep_out_core, arr_out_aa, dep_out_aa;
            bool use_outer_miter = false;
            ImVec2 outer_miter_core(0.0f, 0.0f);
            ImVec2 outer_miter_aa(0.0f, 0.0f);
            if (opts.join == LineJoin::Miter && can_miter_math && miter_ratio <= miter_limit) {
                const ImVec2 outer_miter = vec_mul(vec_add(on0, on1), 1.0f / one_plus_cos);
                outer_miter_core = vec_add(v, vec_mul(outer_miter, r_in));
                outer_miter_aa = vec_add(v, vec_mul(outer_miter, r_out));
                if (is_finite_pt(outer_miter_core.x, outer_miter_core.y) &&
                    is_finite_pt(outer_miter_aa.x, outer_miter_aa.y)) {
                    use_outer_miter = true;
                }
            }
            if (use_outer_miter) {
                arr_out_core = dep_out_core = outer_miter_core;
                arr_out_aa = dep_out_aa = outer_miter_aa;
            } else if (opts.join == LineJoin::Round) {
                arr_out_core = vec_add(v, vec_mul(on0, r_in));
                arr_out_aa = vec_add(v, vec_mul(on0, r_out));
                dep_out_core = vec_add(v, vec_mul(on1, r_in));
                dep_out_aa = vec_add(v, vec_mul(on1, r_out));
                float sweep = std::atan2(
                    on0.x * on1.y - on0.y * on1.x,
                    on0.x * on1.x + on0.y * on1.y);
                if (!can_miter_math)
                    sweep = (outer_sign < 0.0f) ? kPi : -kPi;
                emit_round_fan(v, pivot, on0, sweep);
            } else {
                // Bevel join (or Miter fallback when miter_ratio > miter_limit, overflow, or 180-deg reversal).
                arr_out_core = vec_add(v, vec_mul(on0, r_in));
                arr_out_aa = vec_add(v, vec_mul(on0, r_out));
                dep_out_core = vec_add(v, vec_mul(on1, r_in));
                dep_out_aa = vec_add(v, vec_mul(on1, r_out));

                if (r_in > 0.0f &&
                    is_finite_pt(pivot.x, pivot.y) &&
                    is_finite_pt(arr_out_core.x, arr_out_core.y) &&
                    is_finite_pt(dep_out_core.x, dep_out_core.y)) {
                    batch.push_tri(pivot, color, arr_out_core, color, dep_out_core, color, uv);
                }

                if (aa > 0.0f &&
                    is_finite_pt(arr_out_aa.x, arr_out_aa.y) &&
                    is_finite_pt(dep_out_aa.x, dep_out_aa.y)) {
                    if (!can_miter_math) {
                        // 180-degree reversal: bevel straight across vertex tip along t0.
                        const ImVec2 tip_a = vec_add(arr_out_aa, vec_mul(t0, aa));
                        const ImVec2 tip_d = vec_add(dep_out_aa, vec_mul(t0, aa));
                        if (is_finite_pt(tip_a.x, tip_a.y) && is_finite_pt(tip_d.x, tip_d.y)) {
                            if (r_in > 0.0f &&
                                is_finite_pt(arr_out_core.x, arr_out_core.y) &&
                                is_finite_pt(dep_out_core.x, dep_out_core.y)) {
                                batch.push_quad(
                                    arr_out_core, color, dep_out_core, color,
                                    tip_d, col_trans, tip_a, col_trans, uv);
                                batch.push_tri(arr_out_core, color, arr_out_aa, col_trans, tip_a, col_trans, uv);
                                batch.push_tri(dep_out_core, color, tip_d, col_trans, dep_out_aa, col_trans, uv);
                            } else {
                                batch.push_tri(v, color, arr_out_aa, col_trans, tip_a, col_trans, uv);
                                batch.push_tri(v, color, tip_a, col_trans, tip_d, col_trans, uv);
                                batch.push_tri(v, color, tip_d, col_trans, dep_out_aa, col_trans, uv);
                            }
                        }
                    } else if (r_in > 0.0f &&
                               is_finite_pt(arr_out_core.x, arr_out_core.y) &&
                               is_finite_pt(dep_out_core.x, dep_out_core.y)) {
                        batch.push_quad(
                            arr_out_core, color, dep_out_core, color,
                            dep_out_aa, col_trans, arr_out_aa, col_trans, uv);
                    } else {
                        batch.push_tri(v, color, arr_out_aa, col_trans, dep_out_aa, col_trans, uv);
                    }
                }
            }

            if (outer_sign > 0.0f) {
                // +n is outer (left), -n is inner (right).
                anchors[i].arr.left_in = arr_out_core;
                anchors[i].arr.left_out = arr_out_aa;
                anchors[i].dep.left_in = dep_out_core;
                anchors[i].dep.left_out = dep_out_aa;
                anchors[i].arr.right_in = arr_in_core;
                anchors[i].arr.right_out = arr_in_aa;
                anchors[i].dep.right_in = dep_in_core;
                anchors[i].dep.right_out = dep_in_aa;
            } else {
                // -n is outer (right), +n is inner (left).
                anchors[i].arr.right_in = arr_out_core;
                anchors[i].arr.right_out = arr_out_aa;
                anchors[i].dep.right_in = dep_out_core;
                anchors[i].dep.right_out = dep_out_aa;
                anchors[i].arr.left_in = arr_in_core;
                anchors[i].arr.left_out = arr_in_aa;
                anchors[i].dep.left_in = dep_in_core;
                anchors[i].dep.left_out = dep_in_aa;
            }
        }

        // Emit all segment quads connecting dep[i] to arr[i + 1].
        for (std::size_t i = 0; i < seg_count; ++i) {
            const VertexAnchors& a = anchors[i];
            const VertexAnchors& b = anchors[(i + 1) % n];
            if (r_in > 0.0f) {
                batch.push_quad(
                    a.dep.left_in, color, b.arr.left_in, color,
                    b.arr.right_in, color, a.dep.right_in, color, uv);
            }
            if (aa > 0.0f) {
                batch.push_quad(
                    a.dep.left_in, color, b.arr.left_in, color,
                    b.arr.left_out, col_trans, a.dep.left_out, col_trans, uv);
                batch.push_quad(
                    a.dep.right_in, color, b.arr.right_in, color,
                    b.arr.right_out, col_trans, a.dep.right_out, col_trans, uv);
            }
        }
    }

    batch.flush();
}

}  // namespace caliper_ui
