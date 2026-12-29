// The panel and the load surface use the run state that the session publishes.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/tests/runs_pane_fake_runner.h"
#include "blueprint_test_workspace.h"
#include "core/commands/command.h"
#include "core/commands/queue.h"
#include "core/session/frame_snapshot.h"
#include "core/session/page_snapshot.h"
#include "core/session/runner_commands.h"
#include "core/session/session.h"
#include "runtime/live/live_attach.h"
#include "runtime/loading/loading_run.h"
#include "runtime/loading/workspace_loading.h"
#include "support/attached_run.h"
#include "support/builder/page_session.h"
#include "support/headless_page_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <utility>

using namespace caliper_host;
using blueprint_test::HeadlessPageUi;
using blueprint_test::PageSession;
using blueprint_test::write_instrument;
using blueprint_test::write_live_panel;
using caliper_test::AttachedRun;
using caliper_test::drawn_words;

TEST_CASE("run status: a panel without data and panel.data give the text of the run, with or without an attached script") {
    const auto ws = blueprint_test::fresh_dir("detached-run");
    write_live_panel(ws, "loss");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    auto& session = *fixture.app.session();
    runs_panel_test::FakeRunner runner;
    session.set_model_runner(&runner);
    auto* const detached = session.run_control();   // no script is attached
    AttachedRun attached;
    const caliper_live::Attachment attachment;
    // The words in the panel without their spaces.
    const auto draw = [&] {
        LoadingRun run(session.run_control(), attachment, false, false);
        do ui.frame(fixture.app, [&] { fixture.page.draw(fixture.app, "headless", nullptr); });
        while (ui.new_glyphs);
        float bounds[4];
        REQUIRE(fixture.page.item_rect("panel:loss", bounds));
        const ImRect area(bounds[0], bounds[1], bounds[0] + bounds[2], bounds[1] + bounds[3]);
        return drawn_words(area);
    };
    // The words for the only run of the app's list. No state gives a list without a run.
    const auto panel = [&](const char* state, bool is_attached) {
        caliper_builder::RunEntry entry;
        entry.id = "mnist-1";
        entry.attached = is_attached;
        runner.runs.clear();
        if (state) {
            entry.state = attached.st.state = state;
            runner.runs = {entry};
        }
        session.set_run_control(is_attached ? &attached : detached);
        return draw();
    };
    const auto answer = [&](const std::string& known = {}) {
        caliper_builder::CommandInvocation request;
        request.name = "panel.data";
        request.args = {{"panel", "loss"}, {"known", known}};
        auto pending = session.queue().submit(std::move(request));
        const auto out = fixture.answer(pending);
        REQUIRE(out.ok);
        return out.result();
    };
    // The same words as in the drawn panel, below its title.
    const auto words = [&] {
        const auto gate = answer()["source_gate"];
        std::string out = "loss" + gate["title"].get<std::string>() + gate["detail"].get<std::string>();
        out.erase(std::remove(out.begin(), out.end(), ' '), out.end());
        return out;
    };
    const std::pair<std::string, std::string> texts[] = {
        {"running", "lossWaitingforDataNodataforthesourcelossyet."},
        {"paused", "lossRunPausedResumetherunformoresteps."},
        {"finished", "lossRunFinishedScrubtheretainedsteps,orstartanewrun."},
        {"exited", "lossRunEndedOpenaretainedstep,orstarttherunagain."},
    };
    for (const auto& [state, text] : texts)
        for (const bool is_attached : {true, false}) {
            CAPTURE(state);
            CAPTURE(is_attached);
            CHECK(panel(state.c_str(), is_attached) == text);
            CHECK(words() == text);
        }
    CHECK(panel(nullptr, false) == "lossWaitingforDataRunyourscriptwithPython,andCaliperAppattachestoit.");
    CHECK(words() == "lossWaitingforDataRunyourscriptwithPython,andCaliperAppattachestoit.");
    // A script that ended without a last message keeps its old state, and the list of the app has the end.
    panel("running", true);
    runner.runs[0].state = "exited";
    CHECK(draw() == texts[3].second);
    CHECK(words() == texts[3].second);
    // A pause gives a new answer to a caller that has the last one.
    panel("running", true);
    const std::string version = answer()["version"];
    CHECK(answer(version)["unchanged"] == true);
    panel("paused", true);
    const auto paused = answer(version);
    CHECK(paused["unchanged"] == false);
    CHECK(paused["source_gate"]["title"] == "Run Paused");
    session.set_run_control(detached);
    session.set_model_runner(nullptr);
}

TEST_CASE("run status: the published frame gives how the run of the runner's list failed") {
    const std::filesystem::path ws = blueprint_test::fresh_dir("run-failure");
    write_instrument(ws, "board", "Board");
    HeadlessPageUi ui;
    PageSession fixture(ws);
    fixture.open("board");
    caliper_builder::Session& session = *fixture.app.session();
    runs_panel_test::FakeRunner runner;
    caliper_builder::RunEntry failed;
    failed.id = "mnist-1";
    failed.state = "failed";
    failed.exit_code = 1;
    failed.exit_failure = "The script ended with exit code 1";
    failed.last_line = "ModuleNotFoundError: No module named 'torch'";
    runner.runs = {failed};
    session.set_model_runner(&runner);
    const auto frame = session.publish_frame();
    session.set_model_runner(nullptr);
    REQUIRE(frame);
    REQUIRE(frame->page);
    ProjectLoading load;
    const auto status = load.run_status(frame->page->load_state, false, frame->page->load_reason);
    REQUIRE(status);
    CHECK(status->title == "Run Failed");
    CHECK(status->detail == "The script ended with exit code 1. The output is in runs/mnist-1/output.log.");
    CHECK(load.run_failed());
}
