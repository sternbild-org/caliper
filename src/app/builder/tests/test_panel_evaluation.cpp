// A panel asks for scores on the frame thread. The test owns the run and
// checks which refusals reach the app and the browser through the session.
#include "app/builder/app_session.h"
#include "app/builder/blueprint_page.h"
#include "core/commands/queue.h"
#include "core/session/frame_snapshot.h"
#include "core/session/page_snapshot.h"
#include "core/session/session.h"
#include "runtime/blueprint_runtime/blueprint_mirror.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/tests/exemplar_test_support.h"
#include "support/blueprint_instrument_fixture.h"
#include "support/builder/page_session.h"

#include <doctest/doctest.h>
#include <imgui_internal.h>

#include <cstdint>
#include <filesystem>
#include <future>
#include <string>
#include <utility>

namespace {

namespace cb = caliper_builder;

struct ScoreRun final : cb::RunControl {
    std::string attachment = "script";
    bool requested = false;
    cb::RunState state() override {
        cb::RunState run;
        run.attached = !attachment.empty();
        if (run.attached) run.state = "running";
        return run;
    }
    std::string control_session() const override { return attachment; }
    cb::Error set_param(const std::string&, const json&) override { return {}; }
    cb::Error run_action(const std::string&) override { return {}; }
    cb::Error pause(cb::RunPauseOp, std::int64_t) override { return {}; }
    cb::CommandOutput interpret(const std::string&, const json&, std::uint32_t request) override {
        if (request)
            return cb::CommandOutput::fail(cb::Error(caliper_codes::kInterpretRefused, "The model refused the input."));
        requested = true;
        return cb::CommandOutput::ok({{"request_id", 1}, {"pending", true}, {"result", nullptr}});
    }
};

TEST_CASE("A score request can report a refusal only on its own attachment") {
    const auto text = exemplar_test::make_two_panel_inline_blueprint("Scores", "input", 0, "scores", R"luau(
local sent = false
return { draw = function(_ctx: UiContext): ()
    if not sent then
        sent = true
        cmd.run("run.eval", {values = {0}, shape = {1}, reply = "scores", key = "scan", tag = 1})
    end
end }
)luau", "other", "return { draw = function(_ctx: UiContext): () end }");
    const std::filesystem::path ws = blueprint_test::fresh_dir("panel-evaluation");
    caliper_test::write_blueprint_instrument(ws / "instruments/board", "board",
                                            "test.board", "1.0.0", text.c_str());
    ScoreRun run;
    AppSession::Hooks hooks;
    hooks.detach = [&](const std::string& attachment) {
        if (attachment != run.attachment) return false;
        run.attachment.clear();
        return true;
    };
    blueprint_test::HeadlessPageUi ui;
    blueprint_test::PageSession fixture(ws, {}, hooks);
    auto& session = *fixture.app.session();
    session.set_run_control(&run);
    // Draw the piece synchronously to place Detach between the request and its poll.
    BlueprintPage page(false);
    REQUIRE(page.request_open(fixture.app, "board"));
    std::string error;
    fixture.frames_until([&] { return page.request_answered(&error); });
    REQUIRE_MESSAGE(error.empty(), error);
    REQUIRE(page.take_open(fixture.app));
    page.enter(fixture.app);
    const auto draw = [&] {
        ui.frame(fixture.app, [&] { page.draw(fixture.app, "headless", nullptr); });
    };
    draw();
    const auto generation = page.stroke_runtime()->blueprint_generation();
    session.queue().drain();
    REQUIRE(run.requested);

    // The browser can submit Detach between the request and the poll of its result.
    bool detached = false;
    SUBCASE("The person detaches") { detached = true; }
    SUBCASE("The model refuses the input on the same attachment") { detached = false; }
    std::future<cb::CommandResult> detach;
    if (detached) {
        cb::CommandInvocation command;
        command.origin = cb::CommandOrigin::ui;
        command.client = command.connection = "browser";
        command.name = "app.detach";
        command.args = {{"attachment", run.attachment}};
        detach = session.queue().submit(std::move(command));
    }
    draw();
    session.queue().drain();
    if (detached) REQUIRE(detach.get().ok);
    draw();  // The page receives the poll result.
    session.queue().drain();  // Apply any notice that the page posted.
    draw();  // Both clients read its publication.
    REQUIRE(page.stroke_runtime()->blueprint_generation() == generation);
    cb::CommandInvocation read;
    read.name = "page.snapshot";
    read.origin = cb::CommandOrigin::ui;
    read.client = read.connection = "browser";
    read.args = json::object();
    const auto answer = session.invoke(std::move(read));
    REQUIRE_MESSAGE(answer.ok, answer.error.message);
    const auto decoded = cb::page_snapshot_from_json(cb::command_result_value(answer));
    REQUIRE_MESSAGE(decoded.ok(), decoded.why);
    BlueprintMirror browser;
    browser.set_person_window(true);
    REQUIRE(browser.apply(decoded.snapshot).frame);
    REQUIRE(browser.blueprint());
    BlueprintTextures textures;
    BlueprintRuntime web(textures, true);
    web.set_isolated({}, false, &browser.pieces());
    web.set_source(&browser.panels());
    web.set_instruments(&browser.events(), &browser.run());
    web.set_instrument_state(&browser.values(), &browser.history());
    web.set_blueprint(*browser.blueprint());
    const auto& frame = browser.frame_snapshot();
    web.set_frame_snapshot(frame.blueprint, frame.page);
    ui.frame([&] {
        ImGui::Begin("Browser");
        web.draw(ImRect({0, 0}, ImGui::GetIO().DisplaySize), house_blueprint_look());
        ImGui::End();
    });
    const auto notice = page.stroke_runtime()->panel_notice("driver");
    const auto web_notice = web.panel_notice("driver");
    if (detached) {
        REQUIRE(run.attachment.empty());
        CHECK(notice.empty());
        CHECK(web_notice.empty());
        CHECK(browser.notices().count("driver") == 0);
    } else {
        CHECK(notice.find("The model refused the input.") != std::string::npos);
        CHECK(web_notice.find("The model refused the input.") != std::string::npos);
        CHECK(browser.notices().at("driver").error.code == caliper_codes::kInterpretRefused);
    }
    page.shutdown();
}

}  // namespace
