// The blueprint driver orders a capture and a launch with the next script step, and a drag follows its target.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/builder_pane.h"
#include "app/pages/instrument_page.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/session/session.h"
#include "runtime/ui/control_press.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <filesystem>
#include <fstream>
#include <future>
#include <ios>
#include <string>
#include <utility>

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

// A command of another client can move the pin in each frame of the drag, and also in the draw of the release.
TEST_CASE("drag driver: a pin that moves in any frame of the drag gets its wire") {
    HeadlessPageUi ui;
    for (int moves_at = 0, last = 1; moves_at < last; ++moves_at) {
        CAPTURE(moves_at);
        const std::filesystem::path ws = blueprint_test::fresh_dir("drag-moved-pin");
        blueprint_test::write_instrument(ws, "board", "Board");
        std::ofstream(ws / "instruments/board/board.blueprint.toml", std::ios::app)
            << "[[source]]\nid = 'loss'\ncatalog = 'live:loss'\n[[source]]\nid = 'accuracy'\ncatalog = 'live:accuracy'\n"
               "[[panel]]\nid = 'above'\nprimitive = 'series'\nbind = { y = 'loss' }\n"
               "[[panel]]\nid = 'below'\nprimitive = 'series'\nbind = { y = 'loss' }\n";
        PageSession fixture(ws);
        fixture.open("board");
        auto& page = fixture.page;
        page.builder()->set_build_mode(true);
        page.builder()->set_graph_mode(true);
        const auto draw = [&](BlueprintUiDriver& driver) {
            fixture.app.frame();
            driver.feed(page);
            driver.begin_draw("blueprint", fixture.app);
            ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
            driver.finish_draw(page, fixture.app, {});
        };
        const auto pin_y = [&] {
            BlueprintRect at;
            REQUIRE(page.builder()->item_rect("graph:pin:panel:below:y", &at));
            return at.y;
        };
        BlueprintUiDriver idle("", "");
        draw(idle), draw(idle);
        const float before = pin_y();

        BlueprintUiDriver driver("drag graph:pin:source:accuracy:out to graph:pin:panel:below:y steps 3", "");
        std::future<caliper_builder::CommandResult> removed;
        for (last = 0; !driver.done() || !driver.released(); ++last) {
            if (last == moves_at) {
                caliper_builder::CommandInvocation remove;
                remove.name = "panel.remove";
                remove.args = {{"id", "above"}};
                remove.origin = caliper_builder::CommandOrigin::api;
                removed = fixture.app.session()->queue().submit(std::move(remove));
            }
            draw(driver);
        }
        REQUIRE(removed.valid());
        const auto result = fixture.answer(removed);
        REQUIRE_MESSAGE(result.ok, result.error.message);
        draw(idle), draw(idle);
        CHECK(pin_y() < before);
        CHECK(driver.error().empty());
        CHECK(fixture.app.session()->open_blueprint()->blueprint.find_panel("below")->bind.at("y").bindings.size() == 2);
    }
}
