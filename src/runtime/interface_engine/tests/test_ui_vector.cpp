// Surface transforms, thread ownership and corner tangency.

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_plane_geometry.h"
#include "runtime/interface_engine/ui_vector.h"
#include "runtime/interface_engine/ui_vector_path.h"
#include "support/interface_engine/vector_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <future>
#include <stdexcept>

using caliper_ui::kHalfPi;
using vector_test::HeadlessVectorImGui;

TEST_CASE("ui_vector: Affine2D stack, singular safety, depth overflow, and local_pointer mapping") {
    caliper_ui::VectorSurface surface;
    caliper_ui::VectorPointerScreen ptr;
    ptr.hovered = true;
    ptr.active = true;
    ptr.down = true;
    ptr.pressed = false;
    ptr.released = false;
    ptr.clicked = false;
    ptr.double_clicked = true;
    // Origin = (10, 20), translate(100, 50) -> screen origin = (110, 70)
    // rotate(pi/2): (x, y) -> (-y, x)
    // scale(2, 4): (lx, ly) -> (2*lx, 4*ly) -> rotated (-4*ly, 2*lx) -> screen (110 - 4*ly, 70 + 2*lx)
    // Choose local current = (5, 3) -> screen = (110 - 12, 70 + 10) = (98, 80)
    // Choose local prev    = (4, 1) -> screen = (110 - 4, 70 + 8) = (106, 78) -> screen_delta = (-8, 2)
    // Choose local press   = (1, 2) -> screen = (110 - 8, 70 + 2) = (102, 72)
    ptr.screen_pos = ImVec2(98.0f, 80.0f);
    ptr.screen_delta = ImVec2(-8.0f, 2.0f);
    ptr.screen_press_origin = ImVec2(102.0f, 72.0f);

    surface.begin(nullptr, ImVec2(0.0f, 0.0f), ImVec2(500.0f, 500.0f), ImVec2(10.0f, 20.0f), ptr);

    CHECK(surface.transform_depth() == 0);
    CHECK_FALSE(surface.pop_transform());
    CHECK(surface.has_error());
    surface.clear_error();

    REQUIRE(surface.push_transform());
    surface.translate(100.0f, 50.0f);
    surface.rotate(kHalfPi);
    surface.scale(2.0f, 4.0f);

    const ImVec2 sp = surface.to_screen(5.0f, 3.0f);
    CHECK_NEAR(sp.x, 98.0f, 1e-4f);
    CHECK_NEAR(sp.y, 80.0f, 1e-4f);

    const ImVec2 lp = surface.to_local(98.0f, 80.0f);
    CHECK_NEAR(lp.x, 5.0f, 1e-4f);
    CHECK_NEAR(lp.y, 3.0f, 1e-4f);

    const caliper_ui::VectorLocalPointer lptr = surface.local_pointer();
    CHECK_NEAR(lptr.x, 5.0f, 1e-4f);
    CHECK_NEAR(lptr.y, 3.0f, 1e-4f);
    CHECK_NEAR(lptr.dx, 1.0f, 1e-4f);
    CHECK_NEAR(lptr.dy, 2.0f, 1e-4f);
    CHECK_NEAR(lptr.origin_x, 1.0f, 1e-4f);
    CHECK_NEAR(lptr.origin_y, 2.0f, 1e-4f);
    CHECK_NEAR(lptr.drag_x, 4.0f, 1e-4f);
    CHECK_NEAR(lptr.drag_y, 1.0f, 1e-4f);
    CHECK(lptr.hovered);
    CHECK(lptr.active);
    CHECK(lptr.down);
    CHECK(lptr.dragging);
    CHECK_FALSE(lptr.pressed);
    CHECK_FALSE(lptr.released);
    CHECK(lptr.double_clicked);

    // Singular scale (0, 0) must never produce NaN/Inf.
    REQUIRE(surface.push_transform());
    surface.scale(0.0f, 0.0f);
    const ImVec2 singular_local = surface.to_local(98.0f, 80.0f);
    CHECK(singular_local.x == 0.0f);
    CHECK(singular_local.y == 0.0f);
    const caliper_ui::VectorLocalPointer singular_ptr = surface.local_pointer();
    CHECK(std::isfinite(singular_ptr.x));
    CHECK(std::isfinite(singular_ptr.y));
    CHECK(std::isfinite(singular_ptr.dx));
    CHECK(std::isfinite(singular_ptr.dy));
    REQUIRE(surface.pop_transform());

    // reset_transform restores root origin matrix while preserving stack depth.
    surface.reset_transform();
    CHECK(surface.transform_depth() == 1);
    const ImVec2 reset_sp = surface.to_screen(5.0f, 3.0f);
    CHECK_NEAR(reset_sp.x, 15.0f, 1e-4f);
    CHECK_NEAR(reset_sp.y, 23.0f, 1e-4f);
    REQUIRE(surface.pop_transform());
    CHECK(surface.transform_depth() == 0);

    // No depth guard stops deep nesting.
    for (std::size_t i = 0; i < 1024; ++i) {
        REQUIRE(surface.push_transform());
    }
    CHECK(surface.transform_depth() == 1024);
    CHECK_FALSE(surface.has_error());

    surface.finish();
}

TEST_CASE("ui_vector: the surface refuses a second thread and stays usable on its own thread") {
    caliper_ui::VectorSurface surface;
    surface.begin(nullptr, ImVec2(0.0f, 0.0f), ImVec2(200.0f, 160.0f), ImVec2(0.0f, 0.0f), {});

    const auto on_second_thread = [](auto use) { std::async(std::launch::async, use).get(); };
    CHECK_THROWS_WITH_AS(
        on_second_thread([&] { surface.rect_filled(0.0f, 0.0f, 20.0f, 10.0f, IM_COL32_WHITE); }),
        caliper_codes::kThreadNotOwner, std::logic_error);
    CHECK_THROWS_WITH_AS(
        on_second_thread([&] { (void)surface.primitives_emitted(); }), caliper_codes::kThreadNotOwner, std::logic_error);

    CHECK(surface.primitives_emitted() == 0);
    (void)surface.rect_filled(0.0f, 0.0f, 20.0f, 10.0f, IM_COL32_WHITE);
    CHECK(surface.primitives_emitted() == 1);
}

TEST_CASE("ui_vector: the end of a surface that another thread owns is no error") {
    caliper_ui::VectorSurface surface;
    std::async(std::launch::async, [&] {
        surface.begin(nullptr, ImVec2(0.0f, 0.0f), ImVec2(200.0f, 160.0f), ImVec2(0.0f, 0.0f), {});
    }).get();
    CHECK_THROWS_AS((void)surface.active(), std::logic_error);
}

TEST_CASE("ui_vector: the top right arc of a rounded rectangle meets both sides") {
    HeadlessVectorImGui env;
    ImDrawList* dl = env.begin_window();
    const int first = dl->VtxBuffer.Size;
    const ImVec2 lo(100.0f, 100.0f);
    const ImVec2 hi(900.0f, 700.0f);
    constexpr float radius = 200.0f;

    caliper_ui::VectorSurface surface;
    surface.begin(dl, lo, hi, {}, {});
    caliper_ui::FillOptions opts;
    opts.anti_aliased = false;  // Keep the contour vertices without a fringe.
    surface.rounded_rect_filled(lo.x, lo.y, hi.x - lo.x, hi.y - lo.y, radius, IM_COL32_WHITE, opts);
    surface.finish();

    // The triangles can list the arc endpoints in any order.
    float top_end = lo.x;
    float right_start = hi.y;
    for (int i = first; i < dl->VtxBuffer.Size; ++i) {
        const ImVec2 p = dl->VtxBuffer[i].pos;
        if (p.y == lo.y)
            top_end = std::max(top_end, p.x);
        if (p.x == hi.x)
            right_start = std::min(right_start, p.y);
    }
    env.end_window();

    // Each tangent point is one radius from the corner. Both coordinates round to exact floats here.
    CHECK(hi.x - top_end == radius);
    CHECK(right_start - lo.y == radius);
}
