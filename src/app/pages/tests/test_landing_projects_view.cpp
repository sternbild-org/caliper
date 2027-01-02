#include "app/pages/landing_projects_view.h"

#include "app/pages/landing_screen.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>

TEST_CASE("The empty Projects view opens the new project form from its own row") {
    HeadlessLandingUi ui;
    LandingScreen screen;
    LandingScreen::Context ctx;
    auto draw = [&] { screen.draw(ctx); };
    ui.press("empty:new-project", draw);
    float field[4];
    REQUIRE(screen.item_rect("new-project:name", field));
    ui.press("new-project:name", draw);
    CHECK(ImGui::IsAnyItemActive());
}
