// Dispatch the draw for a live panel on the frame thread.
// The caller owns the core and panel record. Reset uses the frame thread.
// Reset and point projection return false when they cannot give a result.
#pragma once

#include "runtime/scene/scene.h"

#include <cstdint>
#include <string>

struct CaliperCore;
struct CaliperLiveViewsState;

namespace caliper_live_views {

struct View;

void draw_view(CaliperCore* core, CaliperLiveViewsState* S, View& v);
// The text of a view's header after its name ("1,000 points  3-D  10 classes"), as the header draws it.
std::string info_text(const CaliperCore* core, const View& v);
// The f32 clip-from-world matrix of a points view's camera at its render target's size, as the
// draws get it from the scene core (hover, lasso and the browser's self-check project with it).
bool points_mvp(const View& v, float out[16]);
// View `name` as it opened, through what its gestures do one at a time: a points camera fitted
// again to the data's box (F or a double click) and not turning, a heatmap or image fitted to its
// area (a double click), a plot's axes following the data (a double click) on a linear scale, a
// scene's camera as it opened (Reset view), and no selection. Each change goes to the sink as the
// gesture reports it. False: no such view.
bool reset_view(CaliperCore* core, const char* name);
// The fixed 16-colour categorical palette (r | g<<8 | b<<16 | a<<24), the scene core's.
using caliper_scene::kPalette;
// The side in physical pixels of the square a points view draws per point.
float point_size_px(uint64_t n, float scale);

}  // namespace caliper_live_views
