#pragma once
// The layout that a blueprint draws (design/blueprint-format.md). Apart from the blueprint
// commands (session/blueprint_edit.h, which includes this header), so that a page that only
// draws a blueprint needs none of the commands. layout.cpp defines it.
#include <core/blueprint/blueprint.h>

#include <optional>
#include <vector>

namespace caliper_builder {

// The layout a blueprint draws: its own, or the default of the format (one panel
// alone, or a vertical split of every panel in order); empty with no panels.
std::optional<blueprint::LayoutNode> effective_layout(const blueprint::Blueprint& blueprint);

namespace blueprint {

// The shares in percent of a split of two children whose first child takes `first` of the space,
// a number from 0.05 to 0.95: [100 first, 100 - 100 first]. The two numbers come from the shortest
// decimal text of `first` in decimal arithmetic, so that 0.62 gives [62, 38] with no rounding
// error, on each machine. A drag of a divider, a placement and the reader of format 4 use it.
std::vector<double> two_way_shares(double first);

}  // namespace blueprint

}  // namespace caliper_builder
