#include "app/pages/landing_demo_view.h"

#include "app/pages/landing_screen.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

#include <string>

TEST_CASE("A demo with a missing feature offers installation before launch") {
    HeadlessLandingUi ui;
    LandingScreen screen;
    LandingScreen::Context ctx;
    auto& entry = ctx.demos.emplace_back();
    entry.demo.id = "example";
    entry.demo.title = "Example";
    entry.demo.launchable = true;
    entry.missing_features = {"examples"};
    entry.can_install = true;
    std::string installed, launched;
    ctx.install_feature = [&](const auto& id) { installed = id; };
    ctx.launch_demo = [&](const auto& id) { launched = id; };
    screen.show_section(LandingScreen::Section::demos);
    auto draw = [&] { screen.draw(ctx); };
    ui.frame(draw);
    ui.frame(draw);
    float button[4];
    REQUIRE(screen.item_rect("demo:example", button));
    REQUIRE(screen.item_rect("inspector:primary", button));
    CHECK_FALSE(screen.item_rect("demo-launch:example", button));
    ui.click_center(button, draw);
    CHECK(installed == "examples");
    CHECK(launched.empty());
}
