// Curves and stroke joins keep their geometry and hit area under transforms.

#include "runtime/interface_engine/ui_plane_geometry.h"
#include "runtime/interface_engine/ui_vector.h"
#include "runtime/interface_engine/ui_vector_path.h"
#include "support/interface_engine/vector_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>
#include <limits>
#include <vector>

using caliper_ui::kPi;
using vector_test::Bounds2D;
using vector_test::HeadlessVectorImGui;
using vector_test::all_emitted_vertices_finite;
using vector_test::emitted_vertex_bounds;

TEST_CASE("ui_vector: quadratic and cubic Bezier flatness, curved hit-testing, and non-uniform scaled arcs") {
    HeadlessVectorImGui env(true);

    // Quadratic arch: (0, 200) -> control (100, 0) -> (200, 200).
    // Exact apex at t = 0.5 is (100, 100).
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(100.0f, 100.0f);  // Directly on curve apex.
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);
        surface.begin_path();
        REQUIRE(surface.move_to(0.0f, 200.0f));
        REQUIRE(surface.quad_to(100.0f, 0.0f, 200.0f, 200.0f));
        CHECK(surface.path_point_count() >= 16);

        caliper_ui::StrokeOptions s_opts;
        s_opts.id = "quad_arch";
        CHECK(surface.stroke(IM_COL32(255, 255, 255, 255), 4.0f, s_opts));
        CHECK(surface.finish() == "quad_arch");
    }
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(100.0f, 160.0f);  // Empty interior under the arch.
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);
        caliper_ui::StrokeOptions s_opts;
        s_opts.id = "quad_arch";
        CHECK_FALSE(surface.bezier_quad(
            0.0f, 200.0f, 100.0f, 0.0f, 200.0f, 200.0f,
            IM_COL32(255, 255, 255, 255), 4.0f, s_opts));
        CHECK(surface.finish().empty());
    }

    // Cubic arch: (0, 200), c1=(0, 0), c2=(200, 0), p3=(200, 200).
    // Exact apex at t = 0.5 is (100, 50). Verify flatness <= 0.35 px and hit on apex vs miss inside.
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(100.0f, 50.0f);  // On cubic apex.
        surface.begin(dl, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);

        const int v0 = dl->VtxBuffer.Size;
        caliper_ui::StrokeOptions s_opts;
        s_opts.id = "cubic_arch";
        s_opts.anti_aliased = false;
        CHECK(surface.bezier_cubic(
            0.0f, 200.0f, 0.0f, 0.0f, 200.0f, 0.0f, 200.0f, 200.0f,
            IM_COL32(255, 255, 255, 255), 2.0f, s_opts));

        const Bounds2D b = emitted_vertex_bounds(dl, v0);
        // Top of 2 px stroke at y=50 should be within [48.65, 49.35] (half_w=1, flatness<=0.35).
        CHECK(b.min_y >= 48.5f);
        CHECK(b.min_y <= 49.4f);
        CHECK(surface.finish() == "cubic_arch");
        env.end_window();
    }
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        ptr.screen_pos = ImVec2(100.0f, 150.0f);  // Inside the cubic arch.
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(400, 400), ImVec2(0, 0), ptr);
        caliper_ui::StrokeOptions s_opts;
        s_opts.id = "cubic_arch";
        CHECK_FALSE(surface.bezier_cubic(
            0.0f, 200.0f, 0.0f, 0.0f, 200.0f, 0.0f, 200.0f, 200.0f,
            IM_COL32(255, 255, 255, 255), 4.0f, s_opts));
        CHECK(surface.finish().empty());
    }

    // Non-uniform scale(2, 1) with arc_to must produce a true transformed ellipse (rx = 100, ry = 50).
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(0, 0), ImVec2(500, 500), ImVec2(0, 0), ptr);
        surface.translate(200.0f, 200.0f);
        surface.scale(2.0f, 1.0f);
        surface.begin_path();
        REQUIRE(surface.arc_to(0.0f, 0.0f, 50.0f, 0.0f, 2.0f * kPi, false));
        surface.close_path();

        const int v0 = dl->VtxBuffer.Size;
        caliper_ui::FillOptions f_opts;
        f_opts.anti_aliased = false;
        surface.fill(IM_COL32(80, 180, 255, 255), f_opts);
        const Bounds2D b = emitted_vertex_bounds(dl, v0);
        CHECK_NEAR(b.min_x, 100.0f, 0.5f);
        CHECK_NEAR(b.max_x, 300.0f, 0.5f);
        CHECK_NEAR(b.min_y, 150.0f, 0.5f);
        CHECK_NEAR(b.max_y, 250.0f, 0.5f);
        surface.finish();
        env.end_window();
    }
}

TEST_CASE("ui_vector: a rejected fill or stroke uses no quota, and an arc under a scale of 1e6 keeps its steps") {
    HeadlessVectorImGui env(true);
    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    const float inf_f = std::numeric_limits<float>::infinity();

    // 1. Rejected no-ops (empty path, width <= 0, NaN/Inf width, singular scale) do not burn quota.
    {
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(nullptr, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);

        CHECK_FALSE(surface.fill(IM_COL32(255, 255, 255, 255)));
        CHECK_FALSE(surface.stroke(IM_COL32(255, 255, 255, 255), 2.0f));
        CHECK(surface.primitives_emitted() == 0);

        surface.begin_path();
        REQUIRE(surface.move_to(10.0f, 10.0f));
        REQUIRE(surface.line_to(90.0f, 10.0f));
        CHECK_FALSE(surface.stroke(IM_COL32(255, 255, 255, 255), 0.0f));
        CHECK_FALSE(surface.stroke(IM_COL32(255, 255, 255, 255), -3.0f));
        CHECK_FALSE(surface.stroke(IM_COL32(255, 255, 255, 255), nan_f));
        CHECK_FALSE(surface.stroke(IM_COL32(255, 255, 255, 255), inf_f));
        CHECK_FALSE(surface.stroke(IM_COL32(255, 255, 255, 255), -inf_f));
        CHECK(surface.primitives_emitted() == 0);

        REQUIRE(surface.push_transform());
        surface.scale(0.0f, 0.0f);
        CHECK_FALSE(surface.stroke(IM_COL32(255, 255, 255, 255), 2.0f));
        CHECK(surface.primitives_emitted() == 0);
        REQUIRE(surface.pop_transform());

        // Valid stroke increments primitive quota by 1.
        surface.stroke(IM_COL32(255, 255, 255, 255), 2.0f);
        CHECK(surface.primitives_emitted() == 1);
        surface.finish();
    }

    // 2. Huge scaled radii under scale(1e6, 1e6) preserve double-precision arc and round tessellation.
    {
        ImDrawList* dl = env.begin_window();
        caliper_ui::VectorSurface surface;
        caliper_ui::VectorPointerScreen ptr;
        surface.begin(dl, ImVec2(0, 0), ImVec2(1280, 720), ImVec2(0, 0), ptr);
        surface.scale(1e6f, 1e6f);

        surface.begin_path();
        REQUIRE(surface.arc_to(0.0f, 0.0f, 50.0f, 0.0f, 2.0f * kPi, false));
        // Double-precision flatness reaches the 512-step cap instead of float32 fallback of 8 steps.
        CHECK(surface.path_point_count() >= 512);

        const int v0 = dl->VtxBuffer.Size;
        const std::size_t tris_before_cap = surface.triangles_emitted();
        caliper_ui::StrokeOptions sopts;
        sopts.cap = caliper_ui::LineCap::Round;
        sopts.join = caliper_ui::LineJoin::Round;
        sopts.anti_aliased = false;
        const std::vector<ImVec2> corner = {
            ImVec2(0.0f, 0.0f), ImVec2(10.0f, 0.0f), ImVec2(10.0f, 10.0f),
        };
        surface.polyline_stroked(corner, false, IM_COL32(255, 255, 255, 255), 2.0f, sopts);
        // Two 64-step semicircle caps + one 64-step round join + 2 segment quads > 190 triangles.
        CHECK(surface.triangles_emitted() - tris_before_cap >= 190);
        CHECK(all_emitted_vertices_finite(dl, v0));

        surface.finish();
        env.end_window();
    }
}

TEST_CASE("ui_vector: a line that turns back draws at each join, and doubled end points keep the bounds of a segment") {
    HeadlessVectorImGui env(true);

    // 180-degree hairpins across Miter, Bevel, and Round joins (AA off and on).
    const std::vector<ImVec2> hairpin = {
        ImVec2(20.0f, 50.0f),
        ImVec2(100.0f, 50.0f),
        ImVec2(20.0f, 50.0f),
    };
    for (caliper_ui::LineJoin join : {
             caliper_ui::LineJoin::Miter,
             caliper_ui::LineJoin::Bevel,
             caliper_ui::LineJoin::Round}) {
        for (bool aa : {false, true}) {
            ImDrawList* dl = env.begin_window();
            caliper_ui::VectorSurface surface;
            caliper_ui::VectorPointerScreen ptr;
            surface.begin(dl, ImVec2(0, 0), ImVec2(300, 200), ImVec2(0, 0), ptr);
            const int v0 = dl->VtxBuffer.Size;
            caliper_ui::StrokeOptions sopts;
            sopts.join = join;
            sopts.cap = caliper_ui::LineCap::Butt;
            sopts.anti_aliased = aa;
            surface.polyline_stroked(hairpin, false, IM_COL32(255, 255, 255, 255), 10.0f, sopts);
            const Bounds2D b = emitted_vertex_bounds(dl, v0);
            CHECK(b.count > 0);
            surface.finish();
            env.end_window();
        }
    }

    // Coincident points collapse to one segment without NaN.
    ImDrawList* dl = env.begin_window();
    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    surface.begin(dl, ImVec2(0, 0), ImVec2(200, 200), ImVec2(0, 0), ptr);
    const std::vector<ImVec2> dup_seg = {
        ImVec2(20.0f, 50.0f), ImVec2(20.0f, 50.0f),
        ImVec2(80.0f, 50.0f), ImVec2(80.0f, 50.0f),
    };
    const int v0 = dl->VtxBuffer.Size;
    caliper_ui::StrokeOptions sopts;
    sopts.cap = caliper_ui::LineCap::Butt;
    sopts.anti_aliased = false;
    surface.polyline_stroked(dup_seg, false, IM_COL32(255, 255, 255, 255), 10.0f, sopts);
    CHECK(all_emitted_vertices_finite(dl, v0));
    const Bounds2D b = emitted_vertex_bounds(dl, v0);
    CHECK_NEAR(b.min_x, 20.0f, 0.1f);
    CHECK_NEAR(b.max_x, 80.0f, 0.1f);
    CHECK_NEAR(b.min_y, 45.0f, 0.1f);
    CHECK_NEAR(b.max_y, 55.0f, 0.1f);
    surface.finish();
    env.end_window();
}
