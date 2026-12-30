// Draw the project list and place the demo and run beside it.
// The screen supplies the other views and dispatches each request.
#pragma once

#include "app/pages/landing_navigation.h"
#include "app/pages/landing_observations.h"
#include "app/pages/landing_project_form.h"
#include "app/pages/landing_recent_model.h"

#include <functional>
#include <string>

// The frame thread retains only the measured width between draws.
class LandingProjectsView {
public:
    struct Frame {
        LandingRecentModel& projects;
        LandingProjectForm& form;
        LandingNavigation& navigation;
        LandingObservations& observations;
        const std::string& command;
        bool can_open;
        bool can_attach;
        bool can_reveal;
        bool featured;
        bool has_run;
        std::function<void()> draw_demo;
        std::function<void()> draw_questions;
        std::function<void()> draw_run;
    };

    void draw(const Frame& frame, float x0, float y0, float x1, float y1);

private:
    void draw_no_projects(const Frame& frame);
    void draw_recent(const Frame& frame, bool overview);

    float project_buttons_w_ = 0.0f; // Projects' three buttons, measured last frame
};
