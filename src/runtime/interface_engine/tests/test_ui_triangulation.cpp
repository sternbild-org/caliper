#include "runtime/interface_engine/ui_triangulation.h"

#include "runtime/interface_engine/ui_plane_geometry.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace {

using caliper_ui::TriIndex;

// Twice the area of all triangles. Each triangle must name three points of the contour in clockwise order.
double triangles_area_2(const std::vector<ImVec2>& contour, const std::vector<TriIndex>& triangles) {
    double sum = 0.0;
    std::size_t valid = 0;
    for (const TriIndex& t : triangles) {
        if (std::max({t.i0, t.i1, t.i2}) >= contour.size())
            continue;
        const double area = caliper_ui::cross2d(contour[t.i0], contour[t.i1], contour[t.i2]);
        valid += area > 0.0 ? 1 : 0;
        sum += area;
    }
    CHECK(valid == triangles.size());
    return sum;
}

const std::vector<ImVec2> kSquare = {ImVec2(0, 0), ImVec2(100, 0), ImVec2(100, 100), ImVec2(0, 100)};

}  // namespace

TEST_CASE("ui_triangulation: the triangles of a convex and of a concave contour have its area") {
    const std::vector<ImVec2> l_shape = {
        ImVec2(0, 0), ImVec2(60, 0), ImVec2(60, 20), ImVec2(20, 20), ImVec2(20, 60), ImVec2(0, 60)};
    for (const std::vector<ImVec2>& contour : {kSquare, l_shape}) {
        std::vector<TriIndex> triangles;
        caliper_ui::triangulate_simple_cw(contour, triangles);
        CHECK(triangles.size() == contour.size() - 2);
        CHECK(triangles_area_2(contour, triangles) == doctest::Approx(caliper_ui::signed_area_2(contour)));
    }
}

TEST_CASE("ui_triangulation: a bridged hole leaves the area of the ring") {
    const std::vector<ImVec2> hole = {ImVec2(30, 30), ImVec2(30, 70), ImVec2(70, 70), ImVec2(70, 30)};
    std::vector<ImVec2> ring = kSquare;
    REQUIRE(caliper_ui::bridge_hole_into_outer(ring, hole));
    std::vector<TriIndex> triangles;
    caliper_ui::triangulate_simple_cw(ring, triangles);
    CHECK(triangles_area_2(ring, triangles) == doctest::Approx(2.0 * (100.0 * 100.0 - 40.0 * 40.0)));

    // A hole on the right side of its contour finds no edge for the bridge.
    std::vector<ImVec2> away = hole;
    for (ImVec2& p : away)
        p.x += 200.0f;
    std::vector<ImVec2> untouched = kSquare;
    CHECK_FALSE(caliper_ui::bridge_hole_into_outer(untouched, away));
    CHECK(untouched.size() == kSquare.size());
}

TEST_CASE("ui_triangulation: cleaning keeps the corners, and a contour with no area becomes empty") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<ImVec2> cleaned = caliper_ui::clean_contour_for_fill(
        {ImVec2(0, 0), ImVec2(50, 0), ImVec2(100, 0), ImVec2(100, 0), ImVec2(nan, 7), ImVec2(100, 100),
         ImVec2(0, 100), ImVec2(0, 0)});
    REQUIRE(cleaned.size() == kSquare.size());
    for (const ImVec2& corner : kSquare) {
        CHECK(std::any_of(cleaned.begin(), cleaned.end(),
                          [&](const ImVec2& p) { return p.x == corner.x && p.y == corner.y; }));
    }
    CHECK(caliper_ui::clean_contour_for_fill({ImVec2(0, 0), ImVec2(50, 50), ImVec2(100, 100)}).empty());
}

TEST_CASE("ui_triangulation: a contour contains one that touches its boundary, and not a neighbor") {
    const std::vector<ImVec2> touching = {ImVec2(0, 0), ImVec2(40, 0), ImVec2(40, 40), ImVec2(0, 40)};
    const std::vector<ImVec2> neighbor = {ImVec2(100, 0), ImVec2(140, 0), ImVec2(140, 40), ImVec2(100, 40)};
    CHECK(caliper_ui::contour_inside_contour(touching, kSquare));
    CHECK_FALSE(caliper_ui::contour_inside_contour(kSquare, touching));
    CHECK_FALSE(caliper_ui::contour_inside_contour(neighbor, kSquare));
    CHECK(caliper_ui::contour_inside_contour(kSquare, kSquare));
}

TEST_CASE("ui_triangulation: a large self-intersecting contour ends in triangles of its own points") {
    // A star with many windings and thousands of reflex points uses the whole budget of tests.
    constexpr std::size_t kN = 524288;
    std::vector<ImVec2> star;
    star.reserve(kN);
    for (std::size_t i = 0; i < kN; ++i) {
        const double angle = (static_cast<double>(i) * 23.0 * caliper_ui::kTwoPiD) / static_cast<double>(kN);
        const double r = (i % 2 == 0) ? 200.0 : 40.0;
        star.emplace_back(static_cast<float>(300.0 + r * std::cos(angle)),
                          static_cast<float>(300.0 + r * std::sin(angle)));
    }
    std::vector<TriIndex> triangles;
    caliper_ui::triangulate_simple_cw(star, triangles);
    CHECK_FALSE(triangles.empty());
    CHECK(triangles.size() <= kN - 2);
    CHECK(triangles_area_2(star, triangles) > 0.0);
}
