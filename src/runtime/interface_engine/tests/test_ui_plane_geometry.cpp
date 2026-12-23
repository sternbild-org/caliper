#include "runtime/interface_engine/ui_plane_geometry.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace {

// The point operations stay constant expressions.
static_assert(caliper_ui::cross2d(ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1)) > 0.0);
static_assert(caliper_ui::dist_sq_d(ImVec2(1, 1), ImVec2(4, 5)) == 25.0);

}  // namespace

TEST_CASE("ui_plane_geometry: the sign of an area gives the direction, and a large offset keeps the value") {
    for (float at : {0.0f, 1.0e6f}) {
        std::vector<ImVec2> square = {
            ImVec2(at, at), ImVec2(at + 2, at), ImVec2(at + 2, at + 2), ImVec2(at, at + 2)};
        CHECK(caliper_ui::signed_area_2(square) == 8.0);
        std::reverse(square.begin(), square.end());
        CHECK(caliper_ui::signed_area_2(square) == -8.0);
    }
    CHECK(caliper_ui::signed_area_2({ImVec2(0, 0), ImVec2(9, 9)}) == 0.0);
}

TEST_CASE("ui_plane_geometry: a segment ends at its points, and a segment with no length is a point") {
    const ImVec2 a(0, 0);
    const ImVec2 b(10, 0);
    CHECK(caliper_ui::point_segment_dist_sq_d(ImVec2(5, 3), a, b) == 9.0);
    CHECK(caliper_ui::point_segment_dist_sq_d(ImVec2(-3, 4), a, b) == 25.0);
    CHECK(caliper_ui::point_segment_dist_sq_d(ImVec2(13, 4), a, b) == 25.0);
    CHECK(caliper_ui::point_segment_dist_sq_d(ImVec2(3, 4), a, a) == 25.0);
}

TEST_CASE("ui_plane_geometry: inside tests of a triangle and a concave polygon") {
    const ImVec2 a(0, 0);
    const ImVec2 b(10, 0);
    const ImVec2 c(0, 10);
    for (bool reversed : {false, true}) {
        CHECK(caliper_ui::point_in_triangle_unoriented(ImVec2(2, 2), a, reversed ? c : b, reversed ? b : c));
        CHECK_FALSE(caliper_ui::point_in_triangle_unoriented(ImVec2(6, 6), a, reversed ? c : b, reversed ? b : c));
    }
    const float inf = std::numeric_limits<float>::infinity();
    CHECK_FALSE(caliper_ui::point_in_triangle_unoriented(ImVec2(5, 0), a, b, ImVec2(20, 0)));
    CHECK_FALSE(caliper_ui::point_in_triangle_unoriented(ImVec2(2, 2), a, b, ImVec2(0, inf)));

    const std::vector<ImVec2> notched = {
        ImVec2(0, 0), ImVec2(10, 0), ImVec2(10, 10), ImVec2(5, 2), ImVec2(0, 10)};
    CHECK(caliper_ui::point_in_polygon_evenodd(ImVec2(5, 1), notched));
    CHECK_FALSE(caliper_ui::point_in_polygon_evenodd(ImVec2(5, 6), notched));
    CHECK_FALSE(caliper_ui::point_in_polygon_evenodd(ImVec2(5, 0), {a, b}));
}
