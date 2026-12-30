// Draw the current or recent run on the frame thread.
// The screen supplies the preview or a live fallback and dispatches the requested action.
#pragma once

#include "app/pages/landing_navigation.h"
#include "app/pages/landing_observations.h"
#include "app/pages/landing_screen.h"

void draw_landing_run_preview(const LandingScreen::Context& ctx, const LandingScreen::LiveSession* live,
                              LandingNavigation& navigation, LandingObservations& observations);
