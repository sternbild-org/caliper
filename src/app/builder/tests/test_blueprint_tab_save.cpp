// The tab and the save dialog exchange control when the document changes.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/instrument_actions.h"
#include "app/builder/save_prompt.h"
#include "app/pages/instrument_page.h"
#include "app/pages/workspace_tabs.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/commands/registry.h"
#include "core/session/frame_snapshot.h"
#include "core/session/page_snapshot.h"
#include "core/session/page_tab.h"
#include "core/session/session.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_instrument;

TEST_CASE("press driver: the save publishes the tab before the dialog releases the page") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("driver-save-home");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& app = fixture.app;
    auto& page = fixture.page;
    REQUIRE(page.request_new(app, "Run 42"));
    fixture.frames_until([&] { return page.request_answered(nullptr); });
    REQUIRE(page.take_new());
    page.enter(app);
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    SavePrompt prompt;
    BlueprintUiDriver driver("tab ready run-42;press page:home", "");
    driver.set_save_prompt(&prompt);
    bool home = false;
    const auto draw = [&] {
        driver.begin_draw("blueprint", app);
        ui.frame(app, [&] {
            home = page.draw(app, "headless", nullptr, false, &prompt).home;
            prompt.instruments.draw(app);
        });
        driver.finish_draw(page, app, {});
    };
    prompt.instruments.save_untitled(app);
    draw();
    app.session()->queue().drain();  // Supply the catalog for the Save button.
    fixture.finish_jobs();
    draw();
    REQUIRE(ImGui::GetTopMostPopupModal());
    ui.key(ImGuiKey_Enter, draw);
    const auto save = app.session()->queue().peek();
    REQUIRE(save);
    REQUIRE(save->invocation.name == "instrument.save");
    CHECK(save->invocation.origin == caliper_builder::CommandOrigin::ui);

    // The save publishes the files before the queue returns its result.
    // Draw in the drain callback while the dialog still awaits the end.
    app.session()->registry().set_history_observer([&](bool) {
        loader.scan((ws / "instruments").string());
        prompt.instruments.set_catalog(loader, nullptr);
        draw();
    });
    app.frame();
    fixture.finish_jobs();
    app.session()->registry().set_history_observer({});
    REQUIRE_FALSE(app.has_command_jobs());
    REQUIRE(ImGui::GetTopMostPopupModal());
    driver.feed(page);
    REQUIRE(driver.take_log() == std::vector<std::string>{"the tab run-42 opens"});
    draw();  // The dialog consumes the result after the page draws.
    CHECK_FALSE(ImGui::GetTopMostPopupModal());
    CHECK_FALSE(ui.ctx->IO.MouseDown[ImGuiMouseButton_Left]);
    // The page was still behind the dialog in that draw.
    driver.feed(page);
    REQUIRE_FALSE(driver.done());
    draw();
    driver.feed(page);
    CHECK(driver.done());
    CHECK_MESSAGE(driver.error().empty(), driver.error());
    CHECK(home);
    CHECK(driver.take_log() == std::vector<std::string>{"pressed page:home"});
}

TEST_CASE("blueprint page: Home cancels a tab open queued by Don't Save") {
    namespace fs = std::filesystem;
    namespace cb = caliper_builder;
    const fs::path ws = fs::path(CALIPER_BLUEPRINT_TEST_TMP) / "blueprint-page-tab-home";
    std::error_code ec;
    fs::remove_all(ws, ec);
    write_instrument(ws, "meter", "Meter");
    write_instrument(ws, "meter_copy", "Meter Copy");

    HeadlessPageUi ui;
    PageSession fixture(ws);
    auto& app = fixture.app;
    auto& page = fixture.page;
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((fs::path(app.workspace()) / "instruments").string());
    SavePrompt prompt;
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("meter_copy");

    auto& session = *app.session();
    cb::CommandInvocation edit;
    edit.name = "blueprint.set_text";
    edit.args = {{"text", "caliper_blueprint = 4\n[instrument]\ntitle = 'Meter Copy'\ndescription = 'Unsaved'\n"}};
    REQUIRE(session.invoke(std::move(edit)).ok);
    REQUIRE(SavePrompt::state(app) == SavePrompt::Unsaved::yes);

    bool home = false;
    const auto draw = [&] {
        ui.frame(app, [&] {
            prompt.instruments.mark_tabs(app, true, {});
            home = page.draw(app, "headless", nullptr, false, &prompt).home;
            if (!home) page.finish_tab_input(app, prompt);
        });
    };
    draw();
    session.queue().drain();   // complete the catalog reads before selecting a tab
    fixture.finish_jobs();
    draw();
    const auto press = [&](const char* script) {
        BlueprintUiDriver driver(script, "");
        driver.begin_draw("blueprint", app);
        draw();
        driver.finish_draw(page, app, {});
        driver.feed(page);
        REQUIRE(driver.done());
        REQUIRE_MESSAGE(driver.error().empty(), driver.error());
    };
    press("press tab:meter");
    prompt.frame(app);
    REQUIRE(prompt.is_open());
    REQUIRE(prompt.answer("dont-save"));
    prompt.frame(app);

    const auto queued = session.queue().peek();
    REQUIRE(queued);
    CHECK(queued->invocation.name == "instrument.open");
    CHECK(queued->invocation.args.at("id") == "meter");
    std::string error;
    CHECK_FALSE(page.request_answered(&error));

    press("press page:home");
    REQUIRE(home);
    page.leave();
    app.frame();   // release the tab open only after Home
    REQUIRE(page.request_answered(&error));
    CHECK(error.empty());
    CHECK_FALSE(page.take_open(app));

    page.enter(app);   // reopen the project from Home
    draw();
    CHECK(page.instrument_id() == "meter_copy");
    CHECK(prompt.instruments.tabs.marks("meter_copy") == "unsaved");
}

TEST_CASE("blueprint page: a tab press of the browser asks as the app window does, and only its own question takes the answer") {
    namespace fs = std::filesystem;
    namespace cb = caliper_builder;
    using cb::SaveAnswer;
    using Shown = cb::SaveQuestion::State;
    const fs::path ws = blueprint_test::fresh_dir("blueprint-page-tab-browser");
    write_instrument(ws, "meter", "Meter");
    write_instrument(ws, "meter-copy", "Meter Copy");

    HeadlessPageUi ui;
    SavePrompt prompt;
    BlueprintPage* shown_page = nullptr;
    AppSession* shown_app = nullptr;
    AppSession::Hooks hooks;
    hooks.open_tab = [&](const std::string& id) { return shown_page->open_tab(*shown_app, prompt, id); };
    hooks.decide_save = [&](const std::string& question, SaveAnswer answer) { return prompt.answer(question, answer); };
    PageSession fixture(ws, {}, hooks);
    auto& app = fixture.app;
    auto& page = fixture.page;
    shown_page = &page;
    shown_app = &app;
    InstrumentLoader loader({}, (ws / "data").string());
    loader.set_workspace(app.workspace());
    loader.scan((fs::path(app.workspace()) / "instruments").string());
    prompt.instruments.set_catalog(loader, nullptr);
    fixture.open("meter-copy");
    auto& session = *app.session();
    const auto draw = [&] {
        ui.frame(app, [&] {
            cb::PageProject project;
            project.tabs_busy = page.tabs_busy(prompt);
            project.save = prompt.question();
            prompt.instruments.mark_tabs(app, true, std::move(project));
            page.draw(app, "headless", nullptr, false, &prompt);
        });
    };
    draw();
    fixture.finish_jobs();
    draw();
    const auto send = [&](const char* name, nlohmann::json args, cb::CommandOrigin origin = cb::CommandOrigin::ui) {
        cb::CommandInvocation inv;
        inv.name = name;
        inv.args = std::move(args);
        inv.origin = origin;
        inv.client = "browser";
        inv.connection = "browser-session";
        auto reply = session.queue().submit(std::move(inv));
        return fixture.answer(reply);
    };
    const auto press = [&](const char* id) { return send("app.open_tab", {{"id", id}}); };
    const auto decide = [&](const std::string& question, const char* decision) {
        return send("app.decide_save", {{"question", question}, {"decision", decision}});
    };
    const auto project = [&] {
        draw();
        session.publish_frame();
        const auto request = send("page.snapshot", nlohmann::json::object());
        const auto snapshot = cb::page_snapshot_from_json(cb::command_result_value(request));
        REQUIRE_MESSAGE(snapshot.ok(), snapshot.why);
        REQUIRE(snapshot.snapshot.project);
        return *snapshot.snapshot.project;
    };
    // The question waits for the list of the saved instruments, which a job reads.
    const auto wait_for_question = [&] {
        while (!prompt.is_open()) {
            prompt.frame(app);
            app.frame();
            fixture.finish_jobs();
        }
    };
    CHECK_FALSE(project().tabs_busy);
    CHECK(press("nothing").error.code == "instrument.not_found");

    cb::CommandInvocation edit;
    edit.name = "blueprint.set_text";
    edit.args = {{"text", "caliper_blueprint = 4\n[instrument]\ntitle = 'Meter Copy'\ndescription = 'Unsaved'\n"}};
    REQUIRE(session.invoke(std::move(edit)).ok);

    // The tab of the open instrument keeps its changes and asks nothing.
    const auto kept = press("meter-copy");
    REQUIRE_MESSAGE(kept.ok, kept.error.message);
    prompt.frame(app);
    CHECK_FALSE(prompt.waiting());
    CHECK(SavePrompt::state(app) == SavePrompt::Unsaved::yes);

    // No agent presses a tab, and none decides about the changes of the person.
    REQUIRE(press("meter").ok);
    wait_for_question();
    const auto asked = project();
    CHECK(asked.tabs_busy);
    REQUIRE(asked.save);
    CHECK(asked.save->state == Shown::asking);
    CHECK(asked.save->name == "Meter Copy");
    for (const auto origin : {cb::CommandOrigin::agent, cb::CommandOrigin::mcp, cb::CommandOrigin::api, cb::CommandOrigin::viewer}) {
        CHECK(send("app.open_tab", {{"id", "meter"}}, origin).error.code == "command.not_allowed");
        CHECK(send("app.decide_save", {{"question", asked.save->id}, {"decision", "dont_save"}}, origin).error.code == "command.not_allowed");
    }
    CHECK(press("meter").error.code == "command.busy");
    CHECK(decide("another", "dont_save").error.code == "command.not_available");
    prompt.frame(app);
    REQUIRE(project().save);
    CHECK(project().save->id == asked.save->id);

    REQUIRE(decide(asked.save->id, "cancel").ok);
    prompt.frame(app);
    CHECK_FALSE(project().save);
    CHECK_FALSE(project().tabs_busy);
    CHECK(page.instrument_id() == "meter-copy");
    CHECK(SavePrompt::state(app) == SavePrompt::Unsaved::yes);

    // An answer to the question before changes nothing, and Save saves before the next instrument opens.
    REQUIRE(press("meter").ok);
    wait_for_question();
    const auto again = project();
    REQUIRE(again.save);
    CHECK(again.save->id != asked.save->id);
    CHECK(decide(asked.save->id, "dont_save").error.code == "command.not_available");
    REQUIRE(decide(again.save->id, "save").ok);
    CHECK(decide(again.save->id, "dont_save").error.code == "command.not_available");
    while (prompt.waiting()) {
        prompt.frame(app);
        app.frame();
    }
    fixture.finish_jobs();
    std::string error;
    while (!page.request_answered(&error)) app.frame();
    CHECK(error.empty());
    REQUIRE(page.take_open(app));
    CHECK_FALSE(project().save);
    CHECK(page.instrument_id() == "meter");
    std::ifstream saved(ws / "instruments" / "meter-copy" / "meter-copy.blueprint.toml");
    CHECK(std::string(std::istreambuf_iterator<char>(saved), {}).find("Unsaved") != std::string::npos);
}
