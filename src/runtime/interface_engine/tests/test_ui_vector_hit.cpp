#include "runtime/interface_engine/ui_vector_hit.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace {

using caliper_ui::FillOptions;
using caliper_ui::FillRule;
using caliper_ui::LineCap;
using caliper_ui::LineJoin;
using caliper_ui::StrokeOptions;
using caliper_ui::Subpath;

constexpr LineJoin kJoins[] = {LineJoin::Miter, LineJoin::Bevel, LineJoin::Round};

std::vector<ImVec2> box(float low, float high) {
    return {ImVec2(low, low), ImVec2(high, low), ImVec2(high, high), ImVec2(low, high)};
}

}  // namespace

TEST_CASE("ui_vector_hit: the fill rule decides about a box inside a box") {
    const std::vector<Subpath> same_way = {{box(0, 100), true}, {box(30, 70), true}};
    FillOptions options;
    options.id = "ring";
    CHECK(caliper_ui::hit_test_fill(same_way, options, ImVec2(50, 50)));
    options.rule = FillRule::EvenOdd;
    CHECK_FALSE(caliper_ui::hit_test_fill(same_way, options, ImVec2(50, 50)));
    CHECK(caliper_ui::hit_test_fill(same_way, options, ImVec2(15, 50)));
    CHECK_FALSE(caliper_ui::hit_test_fill(same_way, options, ImVec2(150, 50)));

    std::vector<ImVec2> hole = box(30, 70);
    std::reverse(hole.begin(), hole.end());
    options.rule = FillRule::NonZero;
    CHECK_FALSE(caliper_ui::hit_test_fill({{box(0, 100), true}, {hole, true}}, options, ImVec2(50, 50)));
}

TEST_CASE("ui_vector_hit: options with no ID answer only when the caller asks for the test") {
    const std::vector<Subpath> square = {{box(0, 100), true}};
    FillOptions fill;
    StrokeOptions stroke;
    CHECK_FALSE(caliper_ui::hit_test_fill(square, fill, ImVec2(50, 50)));
    CHECK_FALSE(caliper_ui::hit_test_stroke(square, 4.0f, stroke, ImVec2(50, 0)));
    fill.test_hit = true;
    stroke.test_hit = true;
    CHECK(caliper_ui::hit_test_fill(square, fill, ImVec2(50, 50)));
    CHECK(caliper_ui::hit_test_stroke(square, 4.0f, stroke, ImVec2(50, 0)));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(caliper_ui::hit_test_fill({{{ImVec2(nan, 0), ImVec2(0, nan)}, true}}, fill, ImVec2(0, 0)));
    CHECK_FALSE(caliper_ui::hit_test_stroke({{{ImVec2(nan, 0), ImVec2(0, nan)}, true}}, 4.0f, stroke, ImVec2(0, 0)));
}

TEST_CASE("ui_vector_hit: a padding that is negative or not finite counts as zero") {
    const float inf = std::numeric_limits<float>::infinity();
    const std::vector<Subpath> shape = {{box(20, 80), true}};
    const std::vector<Subpath> segment = {{{ImVec2(20, 50), ImVec2(80, 50)}, false}};
    for (float padding : {std::numeric_limits<float>::quiet_NaN(), inf, -inf, -5.0f}) {
        FillOptions fill;
        fill.id = "box";
        fill.hit_padding = padding;
        // With a miter limit of one, an infinite padding would multiply infinity by zero.
        StrokeOptions stroke;
        stroke.id = "seg";
        stroke.miter_limit = 1.0f;
        stroke.hit_padding = padding;
        CHECK(caliper_ui::hit_test_fill(shape, fill, ImVec2(50, 50)));
        CHECK(caliper_ui::hit_test_stroke(segment, 10.0f, stroke, ImVec2(50, 50)));
        CHECK_FALSE(caliper_ui::hit_test_fill(shape, fill, ImVec2(83, 50)));
        CHECK_FALSE(caliper_ui::hit_test_stroke(segment, 10.0f, stroke, ImVec2(83, 50)));
    }
}

TEST_CASE("ui_vector_hit: each cap has its own padded edge") {
    // The line covers x from 20 to 80 and y from 45 to 55. The padding is 4.
    auto hit = [](LineCap cap, ImVec2 at) {
        StrokeOptions options;
        options.id = "cap";
        options.cap = cap;
        options.hit_padding = 4.0f;
        return caliper_ui::hit_test_stroke({{{ImVec2(20, 50), ImVec2(80, 50)}, false}}, 10.0f, options, at);
    };
    // A butt cap ends at 84, and its padded corner is round.
    CHECK(hit(LineCap::Butt, ImVec2(83, 50)));
    CHECK_FALSE(hit(LineCap::Butt, ImVec2(85, 50)));
    CHECK_FALSE(hit(LineCap::Butt, ImVec2(83, 58)));
    // A square cap ends at 89 and keeps its corner.
    CHECK(hit(LineCap::Square, ImVec2(88, 58)));
    CHECK_FALSE(hit(LineCap::Square, ImVec2(90, 50)));
    // A round cap has a radius of 9 around the last point.
    CHECK(hit(LineCap::Round, ImVec2(88, 50)));
    CHECK_FALSE(hit(LineCap::Round, ImVec2(87, 57)));
}

TEST_CASE("ui_vector_hit: one point hits as a dot with a square or a round cap") {
    auto hit = [](LineCap cap, ImVec2 at) {
        StrokeOptions options;
        options.id = "dot";
        options.cap = cap;
        return caliper_ui::hit_test_stroke({{{ImVec2(50, 50)}, false}}, 10.0f, options, at);
    };
    CHECK_FALSE(hit(LineCap::Butt, ImVec2(50, 50)));
    CHECK(hit(LineCap::Round, ImVec2(53, 50)));
    CHECK_FALSE(hit(LineCap::Round, ImVec2(54.5f, 54.5f)));
    CHECK(hit(LineCap::Square, ImVec2(54.5f, 54.5f)));
    CHECK_FALSE(hit(LineCap::Square, ImVec2(56, 50)));
}

TEST_CASE("ui_vector_hit: each join has its own outer corner") {
    const std::vector<Subpath> corner = {{{ImVec2(20, 50), ImVec2(100, 50), ImVec2(100, 130)}, false}};
    for (LineJoin join : kJoins) {
        StrokeOptions options;
        options.id = "corner";
        options.join = join;
        // The first point is out of the radius 5 around the corner, and the second one is out of the diagonal of a bevel.
        CHECK(caliper_ui::hit_test_stroke(corner, 10.0f, options, ImVec2(104.2f, 45.8f)) == (join == LineJoin::Miter));
        CHECK(caliper_ui::hit_test_stroke(corner, 10.0f, options, ImVec2(103, 47)) == (join != LineJoin::Bevel));

        // A very large width and padding gives no value that is not finite, thus the point is still a hit.
        options.miter_limit = 1.0f;
        options.hit_padding = 2e38f;
        CHECK(caliper_ui::hit_test_stroke(corner, 3e38f, options, ImVec2(100, 50)));
    }
}

TEST_CASE("ui_vector_hit: the padding of a bevel join follows its diagonal edge") {
    const std::vector<ImVec2> corner = {ImVec2(20, 50), ImVec2(100, 50), ImVec2(100, 130)};
    const std::vector<ImVec2> square = {ImVec2(20, 50), ImVec2(100, 50), ImVec2(100, 130), ImVec2(20, 130)};
    for (const Subpath& path : {Subpath{corner, false}, Subpath{square, true}}) {
        StrokeOptions options;
        options.id = "bevel";
        options.join = LineJoin::Bevel;
        // The point (103.5, 46.5) is 1.41 pixels out of the diagonal, and the tip (105, 45) of a miter is 3.54 out of it.
        CHECK_FALSE(caliper_ui::hit_test_stroke({path}, 10.0f, options, ImVec2(103.5f, 46.5f)));
        options.hit_padding = 3.0f;
        CHECK(caliper_ui::hit_test_stroke({path}, 10.0f, options, ImVec2(103.5f, 46.5f)));
        CHECK_FALSE(caliper_ui::hit_test_stroke({path}, 10.0f, options, ImVec2(105.0f, 45.0f)));
    }
}

TEST_CASE("ui_vector_hit: a straight point and a reversal of the line add no area") {
    // The top edge of the box has a point in its middle.
    const std::vector<Subpath> hollow = {
        {{ImVec2(0, 0), ImVec2(50, 0), ImVec2(100, 0), ImVec2(100, 100), ImVec2(0, 100)}, true}};
    const std::vector<Subpath> hairpin = {{{ImVec2(20, 50), ImVec2(100, 50), ImVec2(20, 50)}, false}};
    for (LineJoin join : kJoins) {
        StrokeOptions options;
        options.id = "line";
        options.join = join;
        CHECK(caliper_ui::hit_test_stroke(hollow, 4.0f, options, ImVec2(50, 0)));
        CHECK_FALSE(caliper_ui::hit_test_stroke(hollow, 4.0f, options, ImVec2(50, 50)));
        CHECK_FALSE(caliper_ui::hit_test_stroke(hairpin, 10.0f, options, ImVec2(100, 100)));
    }
}
