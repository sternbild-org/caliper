// Script input follows the command jobs and the last layout of the tray.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/instrument_actions.h"
#include "app/builder/save_prompt.h"
#include "app/pages/instrument_page.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/jobs/job_system.h"
#include "core/session/blueprint_edit.h"
#include "core/session/session.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/ui/work_area.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;

TEST_CASE("worker driver: only command jobs in the last draw determine busy") {
    HeadlessPageUi ui;
    PageSession fixture(blueprint_test::fresh_dir("driver-worker"));
    BlueprintUiDriver driver("worker busy;worker idle", "");
    JobsTray tray;
    JobSystem::JobView other;
    other.label = "workspace";
    other.running = true;
    const auto draw = [&] {
        driver.begin_draw("live", fixture.app);
        ui.frame([&] { tray.draw(); });
        driver.finish_draw(fixture.page, fixture.app, tray);
    };
    fixture.scan([&] {
        JobSystem::JobView scan;
        scan.label = "instrument.list";
        scan.running = true;
        tray.begin_frame({scan, other}, 0);
        draw();
    });
    // The drain applied the reply after the last draw, before input.
    REQUIRE_FALSE(fixture.app.has_command_jobs());
    driver.feed(fixture.page);
    REQUIRE(driver.take_log() == std::vector<std::string>{"the worker is busy"});
    tray.begin_frame({other}, JobsTrayPresence::kOpenDelay);
    draw();
    REQUIRE(tray.running_count() == 1);
    driver.feed(fixture.page);
    CHECK(driver.take_log() == std::vector<std::string>{"the worker is idle"});
    CHECK(driver.done());
}

TEST_CASE("press driver: the jobs tray closes and moves the table during a pending press") {
    // The workspace and table from the side chat failure in #246.
    const std::filesystem::path ws = blueprint_test::fresh_dir("driver-side-chat");
    std::filesystem::create_directories(ws / "data");
    std::ofstream(ws / "data/run42_metrics.csv") << "step,loss,accuracy,lr\n0,2.1,0.1,0.000015\n1,2,0.12,0.00003\n";
    HeadlessPageUi ui;
    ui.ctx->IO.DisplaySize = ImVec2(960, 600);
    PageSession fixture(ws);
    // The frame owns the drain. Subscribe before dispatch, then apply the job reply on that thread.
    const auto run = [&](const std::string& name, nlohmann::json args) {
        caliper_builder::CommandInvocation command;
        command.name = name;
        command.args = std::move(args);
        command.origin = caliper_builder::CommandOrigin::ui;
        auto& queue = fixture.app.session()->queue();
        auto result = queue.submit_following(std::move(command));
        queue.drain();
        fixture.finish_jobs();
        const auto reply = result.get();
        REQUIRE_MESSAGE(reply.ok, name << ": " << reply.error.message);
    };
    run("data.import", {{"paths", {"data/run42_metrics.csv"}}, {"run", true}});
    run("blueprint.new", {{"title", "Run 42"}});
    run("source.add", {{"id", "metrics"}, {"catalog", "table:run42_metrics"}});
    const auto dashboard = blueprint_test::dashboard_fixture();
    for (const auto* id : {"curves", "rows"}) {
        const auto* panel = dashboard.find_panel(id);
        REQUIRE(panel);
        auto args = caliper_builder::panel_command_args(*panel);
        args.erase("options");  // The side chat script uses the default chart and table options.
        if (panel->id == "rows") args["place"] = {{"target", "curves"}, {"where", "below"}};
        run("panel.create", std::move(args));
    }
    run("instrument.save", {{"id", "run42-dashboard"}, {"overwrite", true}});
    fixture.open("run42-dashboard");
    InstrumentLoader loader({}, (ws / "appdata").string());
    loader.set_workspace(fixture.app.workspace());
    loader.scan((ws / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    BlueprintUiDriver driver("worker idle; press panel:rows", "");
    JobsTray tray;
    JobSystem::JobView job;
    job.label = "instrument.list";
    const auto draw = [&](double now) {
        driver.begin_draw("blueprint", fixture.app);
        job.running = fixture.app.has_command_jobs();
        tray.begin_frame({job}, now);
        ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", &tray, false, &prompt); });
        driver.finish_draw(fixture.page, fixture.app, tray);
        driver.feed(fixture.page);
    };
    const auto first = ui.ctx->InputEventsNextEventId;
    fixture.scan([&] {
        draw(0);
        draw(JobsTrayPresence::kOpenDelay);
        REQUIRE(tray.open());
    });
    draw(JobsTrayPresence::kOpenDelay);
    REQUIRE(tray.layout_pending());
    REQUIRE_FALSE(driver.done());
    float before[4], after[4];
    REQUIRE(fixture.page.item_rect("panel:rows", before));
    draw(JobsTrayPresence::kOpenDelay + JobsTrayPresence::kCloseDelay);
    REQUIRE_FALSE(tray.open());
    REQUIRE(fixture.page.item_rect("panel:rows", after));
    CHECK(before[1] + before[3] != after[1] + after[3]);
    CHECK(fixture.page.focused_panel() == "rows");
    CHECK(driver.done());
    CHECK_MESSAGE(driver.error().empty(), driver.error());
    CHECK(ui.ctx->InputEventsNextEventId == first);
}
