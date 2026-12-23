// The tessellation of a path: it turns the area of a fill and the width of a stroke into triangles with a soft edge.
//
// No transform, no hit test and no count of shapes belongs here. The vector surface gives the points in screen pixels, and
// it decides about the width and the color of a thin stroke.
//
// The functions keep no state. They write into the batch of the caller and flush it at their end, thus the thread that
// owns the batch calls them. No function fails. A point that is not finite, a contour with no area and a color with no
// alpha give no triangle.
#pragma once

#include "runtime/interface_engine/ui_vector_batch.h"
#include "runtime/interface_engine/ui_vector_path.h"

#include <imgui.h>

#include <vector>

namespace caliper_ui {

// The largest distance in screen pixels between a curve and the lines that replace it. It is less than half a pixel, thus
// the soft edge of one pixel hides it.
inline constexpr float kFlatnessTolPx = 0.35f;

void tessellate_fill(
    const std::vector<Subpath>& paths,
    ImU32 color,
    const FillOptions& opts,
    TriangleBatch& batch);
// `width` is in screen pixels, thus `screen_space_width` of the options has no effect. `close_polygons` also closes each
// open line of three points or more.
void tessellate_stroke(
    const std::vector<Subpath>& paths,
    ImU32 color,
    float width,
    const StrokeOptions& opts,
    bool close_polygons,
    TriangleBatch& batch);

}  // namespace caliper_ui
