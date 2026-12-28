// The blueprint driver orders a capture and a launch with the next script step.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/pages/instrument_page.h"
#include "blueprint_test_workspace.h"
#include "runtime/ui/control_press.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <string>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;

TEST_CASE("pen driver: a step after the capture does not act in a captured frame") {
    HeadlessPageUi ui;
    PageSession fixture(blueprint_test::fresh_dir("pen-off"));
    BlueprintUiDriver driver("pen live;pen off;press page:home", "");
    int captured = 0, homes = 0;
    for (int frame = 0; frame < 9 && !driver.done(); ++frame) {   // three steps of at most three frames
        const bool capture = !driver.pen_phase().empty();   // the app arms the copy before the input
        driver.feed(fixture.page);
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
        driver.begin_draw("blueprint", fixture.app);
        bool home = false;
        ui.frame([&] { home = fixture.page.draw(fixture.app, "headless", nullptr).home; });
        driver.finish_draw(fixture.page, fixture.app, {});
        CHECK_FALSE((capture && home));
        captured += capture;
        homes += home;
    }
    CHECK(driver.done());
    CHECK(captured > 0);
    CHECK(homes == 1);
}

TEST_CASE("press driver: a refused MNIST launch stops only its own script") {
    using Launch = BlueprintUiDriver::MnistLaunch;
    HeadlessPageUi ui;
    AppSession app;
    BlueprintPage page;
    const auto refuse = [&](Launch action, Launch other, const char* screen, const char* name) {
        BlueprintUiDriver driver(std::string("press ") + name + ";page blueprint", "");
        const auto first = ui.ctx->InputEventsNextEventId;
        bool scripted = false;
        driver.begin_draw(screen, app);
        ui.frame([&] {
            CHECK_FALSE(driver.take_mnist_launch(action));
            REQUIRE(caliper_ui::ControlPress::take(name));
            CHECK_FALSE(driver.take_mnist_launch(other));
            scripted = driver.take_mnist_launch(action);
            CHECK_FALSE(driver.take_mnist_launch(action));
        });
        driver.finish_draw(page, app, {});
        driver.feed(page);
        // The app can refuse the launch after the driver advances to the next step.
        if (scripted) driver.mnist_launch_refused();
        CHECK(driver.error() == "MNIST launch refused");
        CHECK(ui.ctx->InputEventsNextEventId == first);
    };
    SUBCASE("Launch") { refuse(Launch::open, Launch::run, "landing", "demo-launch:mnist"); }
    SUBCASE("Run") { refuse(Launch::run, Launch::open, "blueprint", "page:run"); }
}
