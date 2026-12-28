// The filled triangles and hit tests agree on the interior of each contour.

#include "runtime/interface_engine/ui_plane_geometry.h"
#include "runtime/interface_engine/ui_vector.h"
#include "runtime/interface_engine/ui_vector_path.h"
#include "support/interface_engine/vector_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

using caliper_ui::kHalfPi;
using caliper_ui::kPi;
using vector_test::HeadlessVectorImGui;
using vector_test::all_emitted_vertices_finite;

namespace {

double emitted_triangle_area(
    const ImDrawList* dl,
    int vtx_start,
    int idx_start,
    bool opaque_only = true) {
    double total = 0.0;
    const int idx_end = dl->IdxBuffer.Size;
    // Find base vtx offset for the last command (single-batch helper for geometry tests).
    const unsigned int vtx_off = dl->CmdBuffer.Size > 0 ? dl->CmdBuffer.back().VtxOffset : 0u;
    for (int i = idx_start; i + 2 < idx_end; i += 3) {
        const int i0 = static_cast<int>(vtx_off + dl->IdxBuffer[i]);
        const int i1 = static_cast<int>(vtx_off + dl->IdxBuffer[i + 1]);
        const int i2 = static_cast<int>(vtx_off + dl->IdxBuffer[i + 2]);
        if (i0 < vtx_start || i1 < vtx_start || i2 < vtx_start)
            continue;
        const ImDrawVert& v0 = dl->VtxBuffer[i0];
        const ImDrawVert& v1 = dl->VtxBuffer[i1];
        const ImDrawVert& v2 = dl->VtxBuffer[i2];
        if (opaque_only) {
            if (((v0.col >> 24) & 0xFFu) == 0 ||
                ((v1.col >> 24) & 0xFFu) == 0 ||
                ((v2.col >> 24) & 0xFFu) == 0) {
                continue;
            }
        }
        const double ax = static_cast<double>(v1.pos.x) - v0.pos.x;
        const double ay = static_cast<double>(v1.pos.y) - v0.pos.y;
        const double bx = static_cast<double>(v2.pos.x) - v0.pos.x;
        const double by = static_cast<double>(v2.pos.y) - v0.pos.y;
        total += 0.5 * std::fabs(ax * by - ay * bx);
    }
    return total;
}

bool any_emitted_triangle_contains(
    const ImDrawList* dl,
    int vtx_start,
    int idx_start,
    ImVec2 probe) {
    const int idx_end = dl->IdxBuffer.Size;
    const unsigned int vtx_off = dl->CmdBuffer.Size > 0 ? dl->CmdBuffer.back().VtxOffset : 0u;
    auto cross = [](ImVec2 a, ImVec2 b, ImVec2 c) -> double {
        return (static_cast<double>(b.x) - a.x) * (static_cast<double>(c.y) - a.y) -
               (static_cast<double>(b.y) - a.y) * (static_cast<double>(c.x) - a.x);
    };
    for (int i = idx_start; i + 2 < idx_end; i += 3) {
        const int i0 = static_cast<int>(vtx_off + dl->IdxBuffer[i]);
        const int i1 = static_cast<int>(vtx_off + dl->IdxBuffer[i + 1]);
        const int i2 = static_cast<int>(vtx_off + dl->IdxBuffer[i + 2]);
        if (i0 < vtx_start || i1 < vtx_start || i2 < vtx_start)
            continue;
        const ImVec2 a = dl->VtxBuffer[i0].pos;
        const ImVec2 b = dl->VtxBuffer[i1].pos;
        const ImVec2 c = dl->VtxBuffer[i2].pos;
        const double c1 = cross(a, b, probe);
        const double c2 = cross(b, c, probe);
        const double c3 = cross(c, a, probe);
        const bool all_pos = (c1 >= -1e-6 && c2 >= -1e-6 && c3 >= -1e-6);
        const bool all_neg = (c1 <= 1e-6 && c2 <= 1e-6 && c3 <= 1e-6);
        if (all_pos || all_neg)
            return true;
    }
    return false;
}

}  // namespace

TEST_CASE("ui_vector: a concave star and a ring fill their area and hit, and a stroke uses the same path") {
    HeadlessVectorImGui env(true);

    // 5-point concave star centered at (100, 100), outer R = 50, inner r = 20.
    std::vector<ImVec2> star;
    constexpr float kOuterR = 50.0f;
    constexpr float kInnerR = 20.0f;
    for (int i = 0; i < 10; ++i) {
        const float r = (i % 2 == 0) ? kOuterR : kInnerR;
        const float a = -kHalfPi + static_cast<float>(i) * (kPi / 5.0f);
        star.emplace_back(100.0f + r * std::cos(a), 100.0f + r * std::sin(a));
    }
    // Exact star area = 5 * outer_r * inner_r * sin(pi / 5).
    const double expected_star_area = 5.0 * kOuterR * kInnerR * std::sin(static_cast<double>(kPi) / 5.0);

    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(100.0f, 100.0f);  // Center inside star.
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        const int v0 = dl->VtxBuffer.Size;
        const int i0 = dl->IdxBuffer.Size;
        caliper_ui::FillOptions opts;
        opts.id = "star";
        opts.anti_aliased = false;
        CHECK(surface.polygon_filled(star, IM_COL32(255, 200, 80, 255), opts));
        const double area = emitted_triangle_area(dl, v0, i0);
        CHECK(area == doctest::Approx(expected_star_area).epsilon(1e-2));
        CHECK(surface.finish() == "star");
        env.end_window();
    }

    // Concave notch between top tip (-90 deg) and upper-right tip (-18 deg) at angle -54 deg, radius 35:
    // strictly outside the star despite being inside the convex hull!
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        const float notch_a = -kHalfPi + (kPi / 5.0f);
        ptr.screen_pos = ImVec2(100.0f + 35.0f * std::cos(notch_a), 100.0f + 35.0f * std::sin(notch_a));
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);
        caliper_ui::FillOptions opts;
        opts.id = "star";
        CHECK_FALSE(surface.polygon_filled(star, IM_COL32(255, 200, 80, 255), opts));
        CHECK(surface.finish().empty());
    }

    // Multi-contour donut: outer square [0, 100]^2 (area 10000), inner square [30, 70]^2 (area 1600).
    // Expected ring area = 8400.
    auto build_donut = [](caliper_ui::VectorSurface& s) {
        s.begin_path();
        s.move_to(0.0f, 0.0f);
        s.line_to(100.0f, 0.0f);
        s.line_to(100.0f, 100.0f);
        s.line_to(0.0f, 100.0f);
        s.close_path();
        s.move_to(30.0f, 30.0f);
        s.line_to(70.0f, 30.0f);
        s.line_to(70.0f, 70.0f);
        s.line_to(30.0f, 70.0f);
        s.close_path();
    };

    // EvenOdd cuts out the hole: area = 8400, and the hole misses.
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(50.0f, 50.0f);  // Center of hole.
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        build_donut(surface);
        const int v0 = dl->VtxBuffer.Size;
        const int i0 = dl->IdxBuffer.Size;
        caliper_ui::FillOptions opts;
        opts.rule = caliper_ui::FillRule::EvenOdd;
        opts.id = "donut_eo";
        opts.anti_aliased = false;
        CHECK_FALSE(surface.fill(IM_COL32(255, 128, 64, 255), opts));
        CHECK(emitted_triangle_area(dl, v0, i0) == doctest::Approx(8400.0).epsilon(1e-2));

        // Reuse the EXACT same path for stroke() without rebuilding!
        CHECK(surface.path_subpath_count() == 2);
        const std::size_t verts_before_stroke = surface.vertices_emitted();
        surface.stroke(IM_COL32(255, 255, 255, 255), 2.0f);
        CHECK(surface.vertices_emitted() > verts_before_stroke);
        surface.finish();
        env.end_window();
    }

    // Verify ring body hits under EvenOdd.
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(15.0f, 50.0f);  // Inside ring wall.
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);
        build_donut(surface);
        caliper_ui::FillOptions opts;
        opts.rule = caliper_ui::FillRule::EvenOdd;
        opts.id = "donut_eo";
        CHECK(surface.fill(IM_COL32(255, 128, 64, 255), opts));
        CHECK(surface.finish() == "donut_eo");
    }
}

TEST_CASE("ui_vector: an L-shape fills its area and misses in its cutout, and holes and an island decide the hit") {
    HeadlessVectorImGui env(true);

    // L-shape concave polygon: 100x100 minus 60x60 top-right cutout = area 6400.
    const std::vector<ImVec2> l_shape = {
        ImVec2(0.0f, 0.0f),
        ImVec2(40.0f, 0.0f),
        ImVec2(40.0f, 60.0f),
        ImVec2(100.0f, 60.0f),
        ImVec2(100.0f, 100.0f),
        ImVec2(0.0f, 100.0f),
    };
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(70.0f, 30.0f);  // Inside cutout (outside L-shape).
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        const int v0 = dl->VtxBuffer.Size;
        const int i0 = dl->IdxBuffer.Size;
        caliper_ui::FillOptions opts;
        opts.id = "l_shape";
        opts.anti_aliased = false;
        CHECK_FALSE(surface.polygon_filled(l_shape, IM_COL32(100, 200, 255, 255), opts));
        CHECK(emitted_triangle_area(dl, v0, i0) == doctest::Approx(6400.0).epsilon(1e-2));
        surface.finish();
        env.end_window();
    }

    // Two side-by-side holes inside one outer square.
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(25.0f, 50.0f);  // Inside left hole -> miss!
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        surface.begin_path();
        // Outer [0, 100]^2 (area 10000)
        surface.move_to(0.0f, 0.0f);
        surface.line_to(100.0f, 0.0f);
        surface.line_to(100.0f, 100.0f);
        surface.line_to(0.0f, 100.0f);
        surface.close_path();
        // Left hole [10, 40] x [20, 80] (area 1800)
        surface.move_to(10.0f, 20.0f);
        surface.line_to(40.0f, 20.0f);
        surface.line_to(40.0f, 80.0f);
        surface.line_to(10.0f, 80.0f);
        surface.close_path();
        // Right hole [60, 90] x [20, 80] (area 1800)
        surface.move_to(60.0f, 20.0f);
        surface.line_to(90.0f, 20.0f);
        surface.line_to(90.0f, 80.0f);
        surface.line_to(60.0f, 80.0f);
        surface.close_path();

        caliper_ui::FillOptions opts;
        opts.rule = caliper_ui::FillRule::EvenOdd;
        opts.id = "two_holes";
        opts.anti_aliased = false;
        CHECK_FALSE(surface.fill(IM_COL32(255, 255, 255, 255), opts));
        surface.finish();
        env.end_window();
    }

    // Bullseye: outer [0, 100]^2, hole [20, 80]^2, inner island [35, 65]^2.
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(50.0f, 50.0f);  // Inside inner island -> hit!
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        surface.begin_path();
        surface.move_to(0.0f, 0.0f);
        surface.line_to(100.0f, 0.0f);
        surface.line_to(100.0f, 100.0f);
        surface.line_to(0.0f, 100.0f);
        surface.close_path();
        surface.move_to(20.0f, 20.0f);
        surface.line_to(20.0f, 80.0f);
        surface.line_to(80.0f, 80.0f);
        surface.line_to(80.0f, 20.0f);
        surface.close_path();
        surface.move_to(35.0f, 35.0f);
        surface.line_to(65.0f, 35.0f);
        surface.line_to(65.0f, 65.0f);
        surface.line_to(35.0f, 65.0f);
        surface.close_path();

        caliper_ui::FillOptions opts;
        opts.rule = caliper_ui::FillRule::NonZero;
        opts.id = "bullseye";
        opts.anti_aliased = false;
        CHECK(surface.fill(IM_COL32(255, 255, 255, 255), opts));
        surface.finish();
        env.end_window();
    }
}

TEST_CASE("ui_vector: a polygon with too few or non-finite points uses no quota, and a pentagram hits by the fill rule") {
    HeadlessVectorImGui env(true);
    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    const float inf_f = std::numeric_limits<float>::infinity();

    // 1. Degenerate and NaN/Inf contours.
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        // Degenerate 0, 1, 2-point polygons fail cleanly and burn zero primitive quota.
        const std::vector<ImVec2> two_pts = {ImVec2(0, 0), ImVec2(10, 0)};
        CHECK_FALSE(surface.polygon_filled(nullptr, 0, IM_COL32(255, 255, 255, 255)));
        CHECK_FALSE(surface.polygon_filled(two_pts, IM_COL32(255, 255, 255, 255)));
        CHECK(surface.primitives_emitted() == 0);
        CHECK(surface.triangles_emitted() == 0);

        // NaN and Inf vertices are rejected cleanly without emitting vertices or burning quota.
        const std::vector<ImVec2> nan_poly = {
            ImVec2(0, 0), ImVec2(nan_f, 0), ImVec2(10, 10),
        };
        const std::vector<ImVec2> inf_poly = {
            ImVec2(0, 0), ImVec2(inf_f, 0), ImVec2(10, 10),
        };
        CHECK_FALSE(surface.polygon_filled(nan_poly, IM_COL32(255, 255, 255, 255)));
        CHECK(surface.has_error());
        surface.clear_error();
        CHECK_FALSE(surface.polygon_filled(inf_poly, IM_COL32(255, 255, 255, 255)));
        CHECK(surface.has_error());
        surface.clear_error();
        CHECK(surface.primitives_emitted() == 0);
        CHECK(surface.vertices_emitted() == 0);

        surface.finish();
        env.end_window();
    }

    // 2. Self-intersecting 5-pointed pentagram (total exterior turn = 4*pi) must bypass convex fan.
    {
        std::vector<ImVec2> pentagram;
        for (int k = 0; k < 5; ++k) {
            const float a = -kHalfPi + static_cast<float>(k) * (4.0f * kPi / 5.0f);
            pentagram.emplace_back(100.0f + 50.0f * std::cos(a), 100.0f + 50.0f * std::sin(a));
        }
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(100.0f, 100.0f);  // Center has winding number 2.
        surface.begin(dl, ImVec2(0, 0), ImVec2(300, 300), ImVec2(0, 0), ptr);

        const int v0 = dl->VtxBuffer.Size;
        const int i0 = dl->IdxBuffer.Size;
        caliper_ui::FillOptions eo_opts;
        eo_opts.rule = caliper_ui::FillRule::EvenOdd;
        eo_opts.anti_aliased = false;
        eo_opts.id = "pentagram_eo";
        CHECK_FALSE(surface.polygon_filled(pentagram, IM_COL32(255, 200, 80, 255), eo_opts));
        CHECK(surface.triangles_emitted() > 0);
        CHECK(all_emitted_vertices_finite(dl, v0));

        // Convex fan emits every triangle anchored at pentagram[0]; verify ear clipper ran instead.
        const unsigned int vtx_off = dl->CmdBuffer.back().VtxOffset;
        bool all_share_v0 = true;
        for (int i = i0; i + 2 < dl->IdxBuffer.Size; i += 3) {
            const ImVec2 p0 = dl->VtxBuffer[static_cast<int>(vtx_off + dl->IdxBuffer[i])].pos;
            const ImVec2 p1 = dl->VtxBuffer[static_cast<int>(vtx_off + dl->IdxBuffer[i + 1])].pos;
            const ImVec2 p2 = dl->VtxBuffer[static_cast<int>(vtx_off + dl->IdxBuffer[i + 2])].pos;
            auto eq = [](ImVec2 a, ImVec2 b) {
                const float dx = a.x - b.x;
                const float dy = a.y - b.y;
                return dx * dx + dy * dy <= 1e-4f;
            };
            if (!eq(p0, pentagram[0]) && !eq(p1, pentagram[0]) && !eq(p2, pentagram[0]))
                all_share_v0 = false;
        }
        CHECK_FALSE(all_share_v0);

        caliper_ui::FillOptions nz_opts;
        nz_opts.rule = caliper_ui::FillRule::NonZero;
        nz_opts.anti_aliased = false;
        nz_opts.id = "pentagram_nz";
        CHECK(surface.polygon_filled(pentagram, IM_COL32(255, 200, 80, 255), nz_opts));
        CHECK(surface.finish() == "pentagram_nz");
        env.end_window();
    }
}

TEST_CASE("ui_vector: a very large square gives finite vertices, and a very thin rectangle keeps its area") {
    HeadlessVectorImGui env(true);
    ImDrawList* dl = env.begin_window();
    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

    // Huge finite coordinates must never yield NaN/Inf vertices or NaN area bypass.
    const int v_huge = dl->VtxBuffer.Size;
    const std::vector<ImVec2> huge_square = {
        ImVec2(-2e38f, -2e38f),
        ImVec2(2e38f, -2e38f),
        ImVec2(2e38f, 2e38f),
        ImVec2(-2e38f, 2e38f),
    };
    caliper_ui::FillOptions aa_opts;
    aa_opts.anti_aliased = true;
    surface.polygon_filled(huge_square, IM_COL32(255, 255, 255, 255), aa_opts);
    CHECK(all_emitted_vertices_finite(dl, v_huge));

    caliper_ui::FillOptions no_aa;
    no_aa.anti_aliased = false;

    // Thin valid rectangle 1e-4 x 10000 must stay 4 vertices and fill cleanly with area 1.0.
    const int v_thin = dl->VtxBuffer.Size;
    const int i_thin = dl->IdxBuffer.Size;
    const std::size_t tris_before_thin = surface.triangles_emitted();
    surface.rect_filled(0.0f, 0.0f, 1e-4f, 10000.0f, IM_COL32(255, 255, 255, 255), no_aa);
    CHECK(surface.triangles_emitted() - tris_before_thin == 2);
    CHECK(emitted_triangle_area(dl, v_thin, i_thin) == doctest::Approx(1.0).epsilon(1e-3));
    CHECK(all_emitted_vertices_finite(dl, v_thin));

    const int v_thin_aa = dl->VtxBuffer.Size;
    const int i_thin_aa = dl->IdxBuffer.Size;
    surface.rect_filled(0.0f, 0.0f, 1e-4f, 10000.0f, IM_COL32(255, 255, 255, 255), aa_opts);
    CHECK(emitted_triangle_area(dl, v_thin_aa, i_thin_aa, true) == doctest::Approx(1.0).epsilon(1e-3));
    CHECK(all_emitted_vertices_finite(dl, v_thin_aa));

    surface.finish();
    env.end_window();
}

TEST_CASE("ui_vector: a hole that touches its outer contour stays open in the draw list") {
    HeadlessVectorImGui env(true);

    {
        // Hole touches outer vertex (0, 0) at hole.pts[0]; hole area = 2000 -> fill area = 8000.
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(35.0f, 35.0f);  // Inside hole -> miss.
        surface.begin(dl, ImVec2(0, 0), ImVec2(300, 300), ImVec2(0, 0), ptr);

        surface.begin_path();
        surface.move_to(0.0f, 0.0f);
        surface.line_to(100.0f, 0.0f);
        surface.line_to(100.0f, 100.0f);
        surface.line_to(0.0f, 100.0f);
        surface.close_path();
        surface.move_to(0.0f, 0.0f);
        surface.line_to(30.0f, 70.0f);
        surface.line_to(70.0f, 30.0f);
        surface.close_path();

        const int v0 = dl->VtxBuffer.Size;
        const int i0 = dl->IdxBuffer.Size;
        caliper_ui::FillOptions opts;
        opts.rule = caliper_ui::FillRule::EvenOdd;
        opts.anti_aliased = false;
        opts.id = "touch_origin";
        CHECK_FALSE(surface.fill(IM_COL32(255, 255, 255, 255), opts));
        CHECK(emitted_triangle_area(dl, v0, i0) == doctest::Approx(8000.0).epsilon(1e-2));
        CHECK_FALSE(any_emitted_triangle_contains(dl, v0, i0, ImVec2(35.0f, 35.0f)));
        surface.finish();
        env.end_window();
    }
    {
        // Hole touches (0, 0) with deep diagonal (60,80)-(80,60): area = 1400 -> fill area = 8600.
        // Guards same_a / same_c bridge-duplicate ear rejection so no diagonal cuts across the hole.
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(0, 0), ImVec2(300, 300), ImVec2(0, 0), ptr);

        surface.begin_path();
        surface.move_to(0.0f, 0.0f);
        surface.line_to(100.0f, 0.0f);
        surface.line_to(100.0f, 100.0f);
        surface.line_to(0.0f, 100.0f);
        surface.close_path();
        surface.move_to(0.0f, 0.0f);
        surface.line_to(60.0f, 80.0f);
        surface.line_to(80.0f, 60.0f);
        surface.close_path();

        const int v0 = dl->VtxBuffer.Size;
        const int i0 = dl->IdxBuffer.Size;
        caliper_ui::FillOptions opts;
        opts.rule = caliper_ui::FillRule::EvenOdd;
        opts.anti_aliased = false;
        surface.fill(IM_COL32(255, 255, 255, 255), opts);
        CHECK(emitted_triangle_area(dl, v0, i0) == doctest::Approx(8600.0).epsilon(1e-2));
        CHECK_FALSE(any_emitted_triangle_contains(dl, v0, i0, ImVec2(45.0f, 45.0f)));
        surface.finish();
        env.end_window();
    }
    {
        // Hole touches rightmost outer vertex (100, 0) (area 1300 -> 8700) and rightmost edge (100, 50) (area 2400 -> 7600).
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(0, 0), ImVec2(300, 300), ImVec2(0, 0), ptr);

        surface.begin_path();
        surface.move_to(0.0f, 0.0f);
        surface.line_to(100.0f, 0.0f);
        surface.line_to(100.0f, 100.0f);
        surface.line_to(0.0f, 100.0f);
        surface.close_path();
        surface.move_to(100.0f, 0.0f);
        surface.line_to(50.0f, 20.0f);
        surface.line_to(80.0f, 60.0f);
        surface.close_path();

        const int v0 = dl->VtxBuffer.Size;
        const int i0 = dl->IdxBuffer.Size;
        caliper_ui::FillOptions opts;
        opts.rule = caliper_ui::FillRule::EvenOdd;
        opts.anti_aliased = false;
        surface.fill(IM_COL32(255, 255, 255, 255), opts);
        CHECK(emitted_triangle_area(dl, v0, i0) == doctest::Approx(8700.0).epsilon(1e-2));
        CHECK_FALSE(any_emitted_triangle_contains(dl, v0, i0, ImVec2(80.0f, 25.0f)));

        surface.begin_path();
        surface.move_to(0.0f, 0.0f);
        surface.line_to(100.0f, 0.0f);
        surface.line_to(100.0f, 100.0f);
        surface.line_to(0.0f, 100.0f);
        surface.close_path();
        surface.move_to(100.0f, 50.0f);
        surface.line_to(50.0f, 20.0f);
        surface.line_to(20.0f, 50.0f);
        surface.line_to(50.0f, 80.0f);
        surface.close_path();

        const int v1 = dl->VtxBuffer.Size;
        const int i1 = dl->IdxBuffer.Size;
        surface.fill(IM_COL32(255, 255, 255, 255), opts);
        CHECK(emitted_triangle_area(dl, v1, i1) == doctest::Approx(7600.0).epsilon(1e-2));
        CHECK_FALSE(any_emitted_triangle_contains(dl, v1, i1, ImVec2(50.0f, 50.0f)));
        surface.finish();
        env.end_window();
    }

    // Concave outer with a reflex vertex at (20, 50) strictly left of hole's rightmost vertex (60, 50)
    // on the same horizontal line y = 50: hole bridging must ignore the left reflex vertex.
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(50.0f, 50.0f);  // Inside hole -> miss.
        surface.begin(dl, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);

        surface.begin_path();
        // Outer C-like contour: [0,100]^2 with left indentation (0,30)->(20,50)->(0,70), area = 10000 - 400 = 9600.
        surface.move_to(0.0f, 0.0f);
        surface.line_to(100.0f, 0.0f);
        surface.line_to(100.0f, 100.0f);
        surface.line_to(0.0f, 100.0f);
        surface.line_to(0.0f, 70.0f);
        surface.line_to(20.0f, 50.0f);  // Reflex vertex strictly left of M = (60, 50) on y = 50.
        surface.line_to(0.0f, 30.0f);
        surface.close_path();
        // Hole diamond centered at (50, 50) with rightmost vertex M = (60, 50), area = 200.
        surface.move_to(60.0f, 50.0f);
        surface.line_to(50.0f, 40.0f);
        surface.line_to(40.0f, 50.0f);
        surface.line_to(50.0f, 60.0f);
        surface.close_path();

        const int v0 = dl->VtxBuffer.Size;
        const int i0 = dl->IdxBuffer.Size;
        caliper_ui::FillOptions fopts;
        fopts.rule = caliper_ui::FillRule::EvenOdd;
        fopts.anti_aliased = false;
        fopts.id = "concave_hole";
        CHECK_FALSE(surface.fill(IM_COL32(255, 255, 255, 255), fopts));
        CHECK_NEAR(emitted_triangle_area(dl, v0, i0), 9400.0, 1.0);
        CHECK_FALSE(any_emitted_triangle_contains(dl, v0, i0, ImVec2(50.0f, 50.0f)));
        surface.finish();
        env.end_window();
    }
}
