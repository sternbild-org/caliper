// Draw the project form and its folder dialog on the frame thread.
// The form holds the input. The screen supplies the start folder and opens the result.
#pragma once

#include "app/pages/landing_observations.h"
#include "app/pages/landing_project_form.h"
#include "app/pages/landing_screen.h"

#include <functional>
#include <optional>
#include <string>

struct LandingProjectFormView {
    const LandingScreen::Context& ctx;
    LandingProjectForm& form;
    LandingObservations& observations;
    const float (&content_rect)[4];
    std::function<std::string()> dialog_start;

    // Return the selected folder only for a request to open a workspace.
    std::optional<std::string> draw() const;

private:
    using FolderFor = LandingProjectForm::FolderFor;

    void draw_new_project() const;
    std::optional<std::string> draw_folder_dialog(FolderFor what) const;
};
