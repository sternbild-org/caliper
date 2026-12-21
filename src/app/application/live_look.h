// Supply the theme for live controls and views.
// CaliperApp owns the state. The frame thread handles errors within the app.
#pragma once

#include "runtime/live/live_controls.h"
#include "runtime/live/live_views_state.h"

caliper_live::ControlsLook house_controls_look();
caliper_live_views::Look house_view_look();
