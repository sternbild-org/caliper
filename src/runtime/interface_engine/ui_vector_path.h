// The data that describes a path of the vector surface: its lines in screen points and the options of a fill and of a
// stroke. The builder of a path, the hit tests and the tessellation share these types.
//
// No operation belongs here, and no option of a text. The types are plain values with no owner, thus each thread can use
// its own. An option with no valid value is not an error, because each reader of the options replaces it.
#pragma once

#include <imgui.h>

#include <string>
#include <vector>

namespace caliper_ui {

// One line of a path. The last point of a closed line joins the first one.
struct Subpath {
    std::vector<ImVec2> points;
    bool closed = false;
};

enum class FillRule {
    NonZero,
    EvenOdd,
};

enum class LineJoin {
    Miter,
    Round,
    Bevel,
};

enum class LineCap {
    Butt,
    Round,
    Square,
};

struct FillOptions {
    FillRule rule = FillRule::NonZero;
    std::string id;
    bool anti_aliased = true;
    float hit_padding = 0.0f;
    bool test_hit = false;
};

struct StrokeOptions {
    LineJoin join = LineJoin::Miter;
    LineCap cap = LineCap::Butt;
    float miter_limit = 4.0f;
    bool screen_space_width = false;
    std::string id;
    bool anti_aliased = true;
    float hit_padding = 0.0f;
    bool test_hit = false;
};

}  // namespace caliper_ui
