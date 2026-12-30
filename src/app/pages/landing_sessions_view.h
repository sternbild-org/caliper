// Draw Sessions and send each action to its owner on the frame thread.
// The view borrows one frame of input. The screen dispatches requests after the draw.
#pragma once

#include "app/pages/landing_command_editor.h"
#include "app/pages/landing_navigation.h"
#include "app/pages/landing_observations.h"
#include "app/pages/landing_screen.h"
#include "app/pages/landing_session_model.h"
#include "compute/live/discovery.h"

struct LandingSessionsView {
    LandingSessionModel& sessions_;
    LandingNavigation& navigation_;
    LandingObservations& observations_;
    const LandingCommandEditor& editor_;
    const LandingScreen::LiveSession* live;

    void draw_sessions(const LandingScreen::Context& ctx) const;

private:
    // The session list's row of the attached live session.
    bool attached(const caliper_live::SessionEntry& e) const;
};
