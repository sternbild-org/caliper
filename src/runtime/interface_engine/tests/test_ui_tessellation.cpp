#include "runtime/interface_engine/ui_tessellation.h"

#include <doctest/doctest.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {

using caliper_ui::FillOptions;
using caliper_ui::FillRule;
using caliper_ui::LineCap;
using caliper_ui::LineJoin;
using caliper_ui::StrokeOptions;
using caliper_ui::Subpath;

constexpr ImU32 kColor = IM_COL32(200, 220, 255, 255);
constexpr LineJoin kJoins[] = {LineJoin::Miter, LineJoin::Bevel, LineJoin::Round};
constexpr LineCap kCaps[] = {LineCap::Butt, LineCap::Square, LineCap::Round};

struct Bounds {
    float min_x = std::numeric_limits<float>::infinity();
    float min_y = std::numeric_limits<float>::infinity();
    float max_x = -std::numeric_limits<float>::infinity();
    float max_y = -std::numeric_limits<float>::infinity();
};

// The triangles of one call, in a draw list that works without a context, a window or a font.
class Drawing {
public:
    Drawing() {
        shared_.InitialFlags = ImDrawListFlags_AllowVtxOffset;
        list_._ResetForNewFrame();
        batch_.begin(&list_);
    }

    void fill(const std::vector<Subpath>& paths, const FillOptions& options, ImU32 color = kColor) {
        caliper_ui::tessellate_fill(paths, color, options, batch_);
    }
    void stroke(const std::vector<Subpath>& paths, float width, const StrokeOptions& options,
                bool close_polygons = false, ImU32 color = kColor) {
        caliper_ui::tessellate_stroke(paths, color, width, options, close_polygons, batch_);
    }

    int triangles() const { return list_.IdxBuffer.Size / 3; }

    bool finite() const {
        return std::all_of(list_.VtxBuffer.begin(), list_.VtxBuffer.end(),
                           [](const ImDrawVert& v) { return std::isfinite(v.pos.x) && std::isfinite(v.pos.y); });
    }

    Bounds bounds() const {
        Bounds b;
        for (const ImDrawVert& v : list_.VtxBuffer) {
            b.min_x = std::min(b.min_x, v.pos.x);
            b.min_y = std::min(b.min_y, v.pos.y);
            b.max_x = std::max(b.max_x, v.pos.x);
            b.max_y = std::max(b.max_y, v.pos.y);
        }
        return b;
    }

    // The sum of the solid triangles, without the soft edge. Triangles that overlap count twice.
    double area() const {
        double sum = 0.0;
        for (int i = 0; i < triangles(); ++i) {
            if (((vertex(i, 0).col & vertex(i, 1).col & vertex(i, 2).col) & IM_COL32_A_MASK) != 0)
                sum += 0.5 * std::fabs(cross(vertex(i, 0).pos, vertex(i, 1).pos, vertex(i, 2).pos));
        }
        return sum;
    }

    bool covers(ImVec2 p) const {
        for (int i = 0; i < triangles(); ++i) {
            const double sides[] = {cross(vertex(i, 0).pos, vertex(i, 1).pos, p),
                                    cross(vertex(i, 1).pos, vertex(i, 2).pos, p),
                                    cross(vertex(i, 2).pos, vertex(i, 0).pos, p)};
            if (*std::min_element(sides, sides + 3) >= 0.0 || *std::max_element(sides, sides + 3) <= 0.0)
                return true;
        }
        return false;
    }

private:
    const ImDrawVert& vertex(int triangle, int corner) const {
        return list_.VtxBuffer[list_.IdxBuffer[3 * triangle + corner]];
    }
    static double cross(ImVec2 a, ImVec2 b, ImVec2 p) {
        return (double(b.x) - a.x) * (double(p.y) - a.y) - (double(b.y) - a.y) * (double(p.x) - a.x);
    }

    ImDrawListSharedData shared_;
    ImDrawList list_{&shared_};
    caliper_ui::TriangleBatch batch_;
};

Subpath box(float x0, float y0, float x1, float y1) {
    return {{ImVec2(x0, y0), ImVec2(x1, y0), ImVec2(x1, y1), ImVec2(x0, y1)}, true};
}

Subpath reversed(Subpath path) {
    std::reverse(path.points.begin(), path.points.end());
    return path;
}

FillOptions hard_fill(FillRule rule) {
    FillOptions options;
    options.rule = rule;
    options.anti_aliased = false;
    return options;
}

StrokeOptions hard_stroke(LineJoin join, LineCap cap = LineCap::Butt) {
    StrokeOptions options;
    options.join = join;
    options.cap = cap;
    options.anti_aliased = false;
    return options;
}

}  // namespace

TEST_CASE("ui_tessellation: the fill rule decides which contours are holes") {
    const Subpath outer = box(0, 0, 100, 100);
    const Subpath inner = box(30, 30, 70, 70);
    struct Case {
        const char* name;
        std::vector<Subpath> paths;
        FillRule rule;
        double area;
        ImVec2 probe;
        bool covered;
    };
    const Case cases[] = {
        {"even-odd ring", {outer, inner}, FillRule::EvenOdd, 8400.0, ImVec2(50, 51), false},
        {"non-zero ring", {outer, reversed(inner)}, FillRule::NonZero, 8400.0, ImVec2(50, 51), false},
        {"non-zero box in a box", {outer, inner}, FillRule::NonZero, 10000.0, ImVec2(50, 51), true},
        {"two holes", {outer, box(10, 20, 40, 80), box(60, 20, 90, 80)}, FillRule::EvenOdd, 6400.0, ImVec2(25, 51), false},
        {"island in a hole", {outer, reversed(box(20, 20, 80, 80)), box(35, 35, 65, 65)}, FillRule::NonZero, 7300.0,
         ImVec2(50, 51), true},
        {"even-odd box two times", {outer, outer}, FillRule::EvenOdd, 0.0, ImVec2(50, 51), false},
        {"non-zero box two times", {outer, outer}, FillRule::NonZero, 10000.0, ImVec2(50, 51), true},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        Drawing drawing;
        drawing.fill(c.paths, hard_fill(c.rule));
        CHECK(drawing.area() == doctest::Approx(c.area).epsilon(1e-2));
        CHECK(drawing.covers(c.probe) == c.covered);
    }
}

TEST_CASE("ui_tessellation: a hole that touches its outer contour stays open") {
    const Subpath square = box(0, 0, 100, 100);
    // The left side has a notch with its tip at (20, 50), at the height of the right corner of the hole.
    const Subpath notched = {{ImVec2(0, 0), ImVec2(100, 0), ImVec2(100, 100), ImVec2(0, 100), ImVec2(0, 70), ImVec2(20, 50),
                              ImVec2(0, 30)}, true};
    struct Case {
        const char* name;
        Subpath outer;
        std::vector<ImVec2> hole;
        double area;
        ImVec2 probe;
    };
    const Case cases[] = {
        {"at the first corner", square, {ImVec2(0, 0), ImVec2(30, 70), ImVec2(70, 30)}, 8000.0, ImVec2(35, 35)},
        {"with a deep diagonal", square, {ImVec2(0, 0), ImVec2(60, 80), ImVec2(80, 60)}, 8600.0, ImVec2(45, 45)},
        {"at the rightmost corner", square, {ImVec2(100, 0), ImVec2(50, 20), ImVec2(80, 60)}, 8700.0, ImVec2(80, 25)},
        {"at the right side", square, {ImVec2(100, 50), ImVec2(50, 20), ImVec2(20, 50), ImVec2(50, 80)}, 7600.0,
         ImVec2(50, 50)},
        {"beside a notch", notched, {ImVec2(60, 50), ImVec2(50, 40), ImVec2(40, 50), ImVec2(50, 60)}, 9400.0,
         ImVec2(50, 50)},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        Drawing drawing;
        drawing.fill({c.outer, {c.hole, true}}, hard_fill(FillRule::EvenOdd));
        CHECK(drawing.area() == doctest::Approx(c.area).epsilon(1e-3));
        CHECK_FALSE(drawing.covers(c.probe));
    }
}

TEST_CASE("ui_tessellation: points with no area do not change a fill") {
    const Subpath noisy = {{ImVec2(0, 0), ImVec2(0, 0), ImVec2(30, 0), ImVec2(70, 0), ImVec2(100, 0), ImVec2(100, 0),
                            ImVec2(100, 50), ImVec2(100, 100), ImVec2(50, 100), ImVec2(0, 100), ImVec2(0, 40)}, true};
    Drawing square;
    square.fill({noisy}, hard_fill(FillRule::NonZero));
    CHECK(square.area() == doctest::Approx(10000.0).epsilon(1e-2));

    Drawing nothing;
    nothing.fill({{{ImVec2(0, 10), ImVec2(25, 10), ImVec2(60, 10), ImVec2(100, 10)}, true},
                  {{ImVec2(12, 12), ImVec2(12, 12), ImVec2(12, 12)}, true}}, {});
    nothing.fill({box(0, 0, 100, 100)}, {}, IM_COL32(255, 255, 255, 0));
    nothing.stroke({box(0, 0, 100, 100)}, 4.0f, {}, false, IM_COL32(255, 255, 255, 0));
    CHECK(nothing.triangles() == 0);

    // A very thin box keeps its four corners, with a soft edge and without one.
    for (bool soft : {false, true}) {
        FillOptions options;
        options.anti_aliased = soft;
        Drawing thin;
        thin.fill({box(0, 0, 1e-4f, 10000)}, options);
        CHECK(thin.triangles() == (soft ? 10 : 2));
        CHECK(thin.area() == doctest::Approx(1.0).epsilon(1e-3));
        CHECK(thin.finite());
    }
}

TEST_CASE("ui_tessellation: both ends of a line have the same cap") {
    // The line covers y from 45 to 55. A soft edge adds half a pixel to each side.
    struct Case {
        LineCap cap;
        float beyond;
        float tolerance;
    };
    for (const Case& c : {Case{LineCap::Butt, 0.0f, 0.01f}, Case{LineCap::Square, 5.0f, 0.01f},
                          Case{LineCap::Round, 5.0f, caliper_ui::kFlatnessTolPx}}) {
        for (bool soft : {false, true}) {
            CAPTURE(int(c.cap));
            CAPTURE(soft);
            StrokeOptions options = hard_stroke(LineJoin::Miter, c.cap);
            options.anti_aliased = soft;
            Drawing line;
            line.stroke({{{ImVec2(20, 50), ImVec2(80, 50)}, false}}, 10.0f, options);
            const float edge = c.beyond + (soft ? 0.5f : 0.0f);
            const Bounds b = line.bounds();
            CHECK(std::fabs(b.min_x - (20.0f - edge)) <= c.tolerance);
            CHECK(std::fabs(b.max_x - (80.0f + edge)) <= c.tolerance);
            CHECK(std::fabs(b.min_y - (soft ? 44.5f : 45.0f)) <= c.tolerance);
            CHECK(std::fabs(b.max_y - (soft ? 55.5f : 55.0f)) <= c.tolerance);
            CHECK(std::fabs((b.min_x + b.max_x) - 100.0f) <= 0.01f);
        }
    }
}

TEST_CASE("ui_tessellation: each join has its own outer corner, and a miter has a limit") {
    const Subpath corner = {{ImVec2(20, 50), ImVec2(100, 50), ImVec2(100, 130)}, false};
    // (104.2, 45.8) is out of the radius 5 around the corner, and (103, 47) is out of the diagonal of a bevel.
    for (LineJoin join : kJoins) {
        CAPTURE(int(join));
        Drawing bend;
        bend.stroke({corner}, 10.0f, hard_stroke(join));
        CHECK(bend.covers(ImVec2(104.2f, 45.8f)) == (join == LineJoin::Miter));
        CHECK(bend.covers(ImVec2(103.0f, 47.0f)) == (join != LineJoin::Bevel));
        CHECK(bend.covers(ImVec2(101.0f, 49.0f)));
    }

    // The miter of this sharp bend would pass x = 250.
    Drawing sharp;
    sharp.stroke({{{ImVec2(20, 100), ImVec2(200, 100), ImVec2(20, 130)}, false}}, 10.0f, hard_stroke(LineJoin::Miter));
    CHECK(sharp.bounds().max_x <= 206.0f);
}

TEST_CASE("ui_tessellation: a line that turns back stays inside its width") {
    const Subpath hairpin = {{ImVec2(20, 50), ImVec2(100, 50), ImVec2(20, 50)}, false};
    for (LineJoin join : kJoins) {
        for (bool soft : {false, true}) {
            CAPTURE(int(join));
            CAPTURE(soft);
            StrokeOptions options = hard_stroke(join);
            options.anti_aliased = soft;
            Drawing line;
            line.stroke({hairpin}, 10.0f, options);
            CHECK(line.finite());
            const Bounds b = line.bounds();
            CHECK(b.min_x >= 18.0f);
            CHECK(b.max_x <= 107.0f);
            CHECK(b.min_y >= 43.0f);
            CHECK(b.max_y <= 57.0f);
            if (join == LineJoin::Round && !soft)
                CHECK(std::fabs(b.max_x - 105.0f) <= caliper_ui::kFlatnessTolPx);
        }
    }
}

TEST_CASE("ui_tessellation: one point draws a dot with a square or a round cap") {
    // The second path has the same point two times, and it draws the same dot.
    for (const Subpath& point : {Subpath{{ImVec2(50, 50)}, false}, Subpath{{ImVec2(50, 50), ImVec2(50, 50)}, false}}) {
        for (LineCap cap : kCaps) {
            CAPTURE(int(cap));
            Drawing dot;
            dot.stroke({point}, 10.0f, hard_stroke(LineJoin::Miter, cap));
            if (cap == LineCap::Butt) {
                CHECK(dot.triangles() == 0);
                continue;
            }
            const float tolerance = cap == LineCap::Round ? caliper_ui::kFlatnessTolPx : 0.01f;
            const Bounds b = dot.bounds();
            CHECK(std::fabs(b.min_x - 45.0f) <= tolerance);
            CHECK(std::fabs(b.max_x - 55.0f) <= tolerance);
            CHECK(std::fabs(b.min_y - 45.0f) <= tolerance);
            CHECK(std::fabs(b.max_y - 55.0f) <= tolerance);
        }
    }

    Drawing wide;
    wide.stroke({{{ImVec2(0, 0)}, false}}, 4000.0f, hard_stroke(LineJoin::Miter, LineCap::Round));
    CHECK(wide.triangles() == 64);
}

TEST_CASE("ui_tessellation: a stroke closes an open line of three points when the caller asks for it") {
    const Subpath corner = {{ImVec2(0, 0), ImVec2(80, 0), ImVec2(80, 80)}, false};
    for (bool close : {false, true}) {
        Drawing line;
        line.stroke({corner, {{ImVec2(200, 0), ImVec2(280, 0)}, false}}, 4.0f, hard_stroke(LineJoin::Miter), close);
        CHECK(line.covers(ImVec2(40, 41)) == close);
        CHECK(line.covers(ImVec2(240, 1)));
    }
}

TEST_CASE("ui_tessellation: very large points and widths give finite vertices") {
    const Subpath square = box(-2e38f, -2e38f, 2e38f, 2e38f);
    Drawing drawing;
    drawing.fill({square}, {});
    for (LineJoin join : kJoins) {
        for (LineCap cap : kCaps) {
            StrokeOptions options;
            options.join = join;
            options.cap = cap;
            drawing.stroke({{square.points, false}}, 1e37f, options);
            drawing.stroke({{{ImVec2(20, 50), ImVec2(100, 50), ImVec2(100, 130)}, false}}, 2e38f, options);
        }
    }
    CHECK(drawing.triangles() > 0);
    CHECK(drawing.finite());

    Drawing nothing;
    for (float width : {0.0f, -2.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
        nothing.stroke({{{ImVec2(20, 50), ImVec2(100, 50)}, false}}, width, {});
    CHECK(nothing.triangles() == 0);
}
