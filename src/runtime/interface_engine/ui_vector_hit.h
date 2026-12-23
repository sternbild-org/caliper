// The hit tests of the vector surface: they tell if a point of the screen is on a fill or on a stroke.
//
// The pointer, the clip of the canvas and the ID of the last hit do not belong here. The vector surface owns them, and it
// asks no test when the pointer is out of the clip. The surface also tests the box of a text.
//
// The functions read their arguments and keep no state, thus each thread can call them. Both return false for a path
// with no finite point and for options with no ID that also ask for no test. A padding that is negative or not finite
// counts as zero.
#pragma once

#include "runtime/interface_engine/ui_vector_path.h"

#include <imgui.h>

#include <vector>

namespace caliper_ui {

// `p` and the points of `paths` are in screen pixels.
bool hit_test_fill(
    const std::vector<Subpath>& paths,
    const FillOptions& opts,
    ImVec2 p);
// `geom_width` is the width in screen pixels, thus `screen_space_width` of the options has no effect.
bool hit_test_stroke(
    const std::vector<Subpath>& paths,
    float geom_width,
    const StrokeOptions& opts,
    ImVec2 p);

}  // namespace caliper_ui
