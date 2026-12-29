// A field edit must reach the session before the next action when another client reads.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/builder_pane.h"
#include "app/builder/instrument_actions.h"
#include "app/builder/save_prompt.h"
#include "app/pages/instrument_page.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/commands/registry.h"
#include "core/session/session.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_instrument;
using blueprint_test::write_text_panel;

TEST_CASE("blueprint page: a press that leaves a field keeps its edit while an agent reads") {
    namespace cb = caliper_builder;
    const std::filesystem::path ws = blueprint_test::fresh_dir("page-field-press");
    write_instrument(ws, "meter", "Meter");
    write_text_panel(ws, "note");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& app = fixture.app;
    auto& page = fixture.page;
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((std::filesystem::path(app.workspace()) / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("board");
    page.builder()->set_build_mode(true);
    page.focus_panel("note");
    BlueprintUiDriver driver("", "");
    const auto draw = [&] {
        app.frame();
        prompt.frame(app);
        std::thread([&] {  // The read of an agent waits during each draw.
            cb::CommandInvocation read;
            read.name = "blueprint.get";
            read.origin = cb::CommandOrigin::mcp;
            app.session()->queue().submit(std::move(read));
        }).join();
        driver.begin_draw("blueprint", app);
        ui.frame(app, [&] {
            page.draw(app, "headless", nullptr, false, &prompt);
            page.finish_tab_input(app, prompt);
        });
        driver.finish_draw(page, app, {});
    };
    const auto play = [&](const std::string& script) {
        driver = BlueprintUiDriver(script, "");
        driver.set_save_prompt(&prompt);
        while (!driver.done() || !driver.released()) {
            driver.feed(page);
            draw();
        }
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
        // The reads of the agent wait in front of the command of the press.
        fixture.frames_until([&] { return !app.session()->queue().peek(); });
        fixture.finish_jobs();
        draw();
    };
    const auto has = [&](const char* id) { return app.session()->open_blueprint()->blueprint.find_panel(id) != nullptr; };
    draw();
    draw();
    play("press prop:id;type card");
    REQUIRE(has("note"));
    SUBCASE("Undo takes back the edit of the field") {
        play("press bar:undo");
        CHECK(has("note"));
        CHECK(app.session()->registry().history_state(1).redo.size() == 1);
        std::ifstream journal(ws / "journal/commands.jsonl");
        bool undone = false;
        for (std::string line; std::getline(journal, line);) {
            const auto entry = nlohmann::json::parse(line);
            if (entry.at("name") != "history.undo") continue;
            CHECK(entry.at("origin") == "builder");
            undone = true;
        }
        CHECK(undone);
    }
    SUBCASE("Save writes the edit of the field") {
        play("press bar:save");
        CHECK(has("card"));
        CHECK(SavePrompt::state(app) == SavePrompt::Unsaved::no);
    }
    SUBCASE("A project tab asks about the edit of the field") {
        play("press tab:meter");
        while (prompt.waiting() && !prompt.is_open()) draw();
        CHECK(prompt.is_open());
        CHECK(has("card"));
    }
    CHECK_MESSAGE(page.builder()->error().code.empty(), page.builder()->error().code);
}
