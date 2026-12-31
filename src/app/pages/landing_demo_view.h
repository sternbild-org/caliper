// Draw built-in demos and report actions on the frame thread.
// The screen handles activation and dispatches the model requests.
#pragma once

#include "app/pages/landing_demo_model.h"
#include "app/pages/landing_navigation.h"
#include "app/pages/landing_observations.h"
#include "app/pages/landing_screen.h"
#include "app/shell/demo_workspace.h"

#include <functional>
#include <string>

// A view borrows its inputs for one draw.
struct LandingDemoView {
    using DemoEntry = LandingDemoModel::Entry;

    const LandingScreen::Context& ctx;
    LandingDemoModel& demos;
    LandingNavigation& navigation;
    LandingObservations& observations;
    const std::string& command;
    std::function<void(const DemoEntry&)> activate;

    const DemoEntry* featured() const;
    void draw_featured_demo(const DemoEntry& entry) const;
    static void draw_demo_questions(const caliper_host::BuiltInDemo& demo);
    void draw_demos() const;
    void draw_inspector() const;

private:
    void draw_demo_inspector(const DemoEntry& entry) const;
    void draw_demo_action(const DemoEntry& entry, bool featured) const;
};
