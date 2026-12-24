// Decode the coordinates, color and scale of each point in a plot source.
// The caller draws the points and owns the source and callback for the call.
// Any thread can decode a source. Invalid columns or nonfinite coordinates yield no point.
#pragma once

#include <cstdint>
#include <functional>

namespace caliper_ui {

struct UiPlotSourcePoints;

using EmitPoint = std::function<void(double x, double y, double z, std::uint32_t color, float scale)>;

void source_points(const UiPlotSourcePoints& pts, bool three_d, std::uint32_t uniform_col, const EmitPoint& emit);

}  // namespace caliper_ui
