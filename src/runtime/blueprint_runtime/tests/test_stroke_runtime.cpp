// The Stroke Evidence controller inside the blueprint runtime: the notice of a refusal, and the ink that stays through a run,
// an attachment and a tab change.
#include "compute/live/live_source.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/catalog_providers/live_catalog.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_source.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"
#include "runtime/blueprint_runtime/tests/exemplar_test_support.h"
#include "runtime/blueprint_runtime/tests/stroke_test_data.h"
#include "runtime/blueprint_runtime/tests/stroke_test_pen.h"
#include "runtime/blueprint_runtime/tests/stroke_test_surface.h"

#include <core/commands/command.h>
#include <core/session/evaluation_frame.h>
#include <core/session/history.h>
#include <core/session/page_snapshot.h>
#include <core/session/run_control.h>
#include <core/session/session.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace caliper_host::stroke;
using namespace caliper_ui;
using namespace stroke_test;
namespace cb = caliper_builder;
using nlohmann::json;

TEST_CASE("Live Stroke Evidence shares the watch refusal and recovery with the viewer snapshot") {
    auto opened = exemplar_test::open_test_session(blueprint_test::fresh_dir("stroke-watch-notice"), true);
    auto& session = *opened;
    exemplar_test::invoke_ok(session, "blueprint.new");
    exemplar_test::invoke_ok(session, "blueprint.set_text", {{"text", instrument_text()}});
    auto document = session.displayed_open_blueprint();
    REQUIRE(document);
    auto& history = session.history();
    history.select_run("run");
    auto& sources = session.data_sources();
    caliper_host::LiveCatalog::Options catalog_options;
    catalog_options.history = &history;
    auto catalog = std::make_shared<caliper_host::LiveCatalog>(catalog_options);
    REQUIRE(sources.set(cb::CatalogKind::live, catalog));
    caliper_live::Retention sink;
    catalog->connect_evaluations(sink, history.run());
    using Signal = RoutedPen::Signal;
    sink.evaluation({Signal::Connection, 9, {}, 0, 0, true});

    Surface surface;
    ImGui::GetIO().DisplaySize = {2400, 1300};
    caliper_host::SessionPanelSource source(session);
    caliper_host::BlueprintTextures textures;
    caliper_host::BlueprintRuntime runtime(textures, true);
    runtime.set_isolated(CALIPER_EXAMPLES_DIR "/mnist", true);
    runtime.set_instrument_state(&session.values(), &history);
    runtime.set_source(&source);
    runtime.set_blueprint(document->blueprint);
    auto draw = [&] {
        surface.frame([&] {
            runtime.draw(ImRect({0, 0}, ImGui::GetIO().DisplaySize), {});
            return true;
        });
    };
    draw();
    auto* pen = runtime.stroke_controller();
    REQUIRE(pen);
    REQUIRE(pen->bindings.combined);
    const auto& pad = pen->bindings.pad;
    auto edit = [&](char evaluation, float ink) {
        UiFrameInput frame;
        frame.panel_id = pad;
        frame.run = history.run();
        frame.cursor.live = history.cursor().live;
        frame.can_evaluate = true;
        pen->prepare(frame, false);
        Pen::edit(*pen, frame, evaluation, ink);
        pen->accept_input(false);
    };
    edit('a', .25f);
    auto request = pen->submit(pad);
    REQUIRE(request);
    cb::CommandInvocation inv;
    inv.name = request->command.name;
    inv.args = request->command.args;
    inv.source_panel = pad;
    inv.evaluation_run = request->command.evaluation_run;
    inv.evaluation_owner = document->blueprint.evaluation_owner;
    inv.evaluation_id = request->command.evaluation_id;
    inv.evaluation_attachment = "session/9";
    const auto lane = "eval.own1." + cb::evaluation_lane(inv.evaluation_owner, "", false);
    auto watch = cb::watch_evaluation(&sources, inv);
    REQUIRE(watch);
    pen->admitted(watch);
    auto wire = sink.evaluation_control(lane, inv.evaluation_id);
    REQUIRE(wire);
    REQUIRE(wire->issue(9, 42, [] { return true; }));
    sink.evaluation({Signal::Pending, 9, lane, 1, 4});
    sink.evaluation({Signal::Open, 9, lane, 1, 4});
    wire->finish(true, {});
    CHECK_FALSE(advance_evaluation(inv, request->receipt, cb::CommandResult::success("", json::object())));
    sink.evaluation({Signal::Removed, 9, lane, 1, 4});

    const std::string sibling = "conv_layers";
    const std::string sibling_problem = "No script is attached.";
    runtime.note_command_result(sibling, "run.set_param", cb::CommandResult::failure(
        "", cb::Error("run.not_attached", sibling_problem, sibling)), runtime.blueprint_generation());
    session.publish_frame();
    session.note_page_command(sibling, "run.set_param", cb::Error("run.not_attached", sibling_problem, sibling));
    auto snapshot = [&] {
        cb::CommandInvocation get;
        get.name = "page.snapshot";
        get.origin = cb::CommandOrigin::viewer;
        const auto result = session.invoke(std::move(get));
        REQUIRE_MESSAGE(result.ok, result.error.message);
        auto decoded = cb::page_snapshot_from_json(cb::command_result_value(result));
        REQUIRE_MESSAGE(decoded.ok(), decoded.why);
        REQUIRE(decoded.snapshot.frame);
        return std::move(decoded.snapshot);
    };

    draw();
    session.note_page_command(pad, "run.eval", pen->notice());
    const auto refused = snapshot();
    REQUIRE(refused.frame->notices.count(pad) == 1);
    CHECK(refused.frame->notices.at(pad).command == "run.eval");
    const std::string problem = "The evaluation subscription ended.";
    CHECK(refused.frame->notices.at(pad).error.message == problem);
    CHECK(runtime.panel_notice(pad) == "run.eval was refused  " + problem);

    SUBCASE("A snapshot precedes the first draw of another run") {
        history.select_run("replacement");
        CHECK(snapshot().frame->notices.empty());
        return;
    }
    SUBCASE("A new edit clears the refusal") {
        edit('b', .5f);
    }
    SUBCASE("A replacement subscription clears the refusal") {
        sink.evaluation({Signal::Pending, 9, lane, 2, 5});
        sink.evaluation({Signal::Open, 9, lane, 2, 5});
    }
    draw();
    session.note_page_command(pad, "run.eval", pen->notice());
    const auto cleared = snapshot();
    CHECK(cleared.frame_version != refused.frame_version);
    CHECK(cleared.frame->notices.count(pad) == 0);
    CHECK(runtime.panel_notice(pad).empty());
    REQUIRE(cleared.frame->notices.count(sibling) == 1);
    CHECK(cleared.frame->notices.at(sibling).error.message == sibling_problem);
}

TEST_CASE("Live Stroke Evidence sends a refused state one time") {
    auto opened = exemplar_test::open_test_session(blueprint_test::fresh_dir("stroke-refused-state"), true);
    auto& session = *opened;
    exemplar_test::invoke_ok(session, "blueprint.new");
    exemplar_test::invoke_ok(session, "blueprint.set_text", {{"text", instrument_text()}});
    // The controller has no result, thus it writes an empty ID in each draw.
    exemplar_test::invoke_ok(session, "state.set", {{"id", "draw_evaluation"}, {"value", "other"}});

    Surface surface;
    ImGui::GetIO().DisplaySize = {2400, 1300};
    caliper_host::BlueprintTextures textures;
    caliper_host::BlueprintRuntime runtime(textures, true);
    runtime.set_isolated(CALIPER_EXAMPLES_DIR "/mnist", true);
    const auto refused = cb::CommandResult::failure("", cb::Error("command.busy", "The session is busy."));
    std::vector<nlohmann::json> sent;
    const auto draw = [&] {
        const auto frame = session.publish_frame();
        if (runtime.blueprint_generation() == 0) runtime.set_blueprint(frame->blueprint->resolved);
        runtime.set_frame_snapshot(frame->blueprint, frame->page);
        runtime.frame_includes(frame->completed);
        runtime.set_evaluations(frame->graph->evaluations, [](cb::EvaluationChange) {});
        surface.frame([&] {
            runtime.draw(ImRect({0, 0}, ImGui::GetIO().DisplaySize), {});
            return true;
        });
        REQUIRE(runtime.stroke_controller());
        for (const auto& command : runtime.take_control_commands()) {
            REQUIRE(command.name == "state.set");
            sent.push_back(command.args);
            runtime.note_command_answer(command.source_panel, command.window_command, &refused);
        }
    };
    draw();
    CHECK(sent == std::vector<nlohmann::json>{{{"id", "draw_evaluation"}, {"value", ""}}});
    sent.clear();
    for (int i = 0; i < 10; ++i) draw();
    CHECK(sent.empty());
}

struct AttachedRun final : cb::RunControl {
    std::string session;
    cb::RunState now;
    cb::RunState state() override { return now; }
    cb::Error set_param(const std::string&, const json&) override { return {}; }
    std::string control_session() const override { return session; }
    cb::Error run_action(const std::string&) override { return {}; }
    cb::Error pause(cb::RunPauseOp, std::int64_t) override { return {}; }
};

TEST_CASE("Live Stroke Evidence keeps the ink of each instrument through an attachment, a run and a tab change") {
    Surface surface;
    ImGui::GetIO().DisplaySize = {2400, 1300};
    auto bp = instrument(true);
    cb::StepHistory history;
    history.configure(bp);
    AttachedRun run;
    caliper_host::BlueprintTextures textures;
    caliper_host::BlueprintRuntime runtime(textures, true);
    runtime.set_isolated(CALIPER_EXAMPLES_DIR "/mnist", true);
    runtime.set_instruments(nullptr, &run);
    runtime.set_instrument_state(nullptr, &history);
    runtime.set_blueprint(bp);
    auto draw = [&]() -> Controller& {
        surface.frame([&] {
            runtime.draw(ImRect({0, 0}, ImGui::GetIO().DisplaySize), {});
            return true;
        });
        REQUIRE(runtime.stroke_controller());
        return *runtime.stroke_controller();
    };
    auto edit = [&](char evaluation, float ink, const char* action) {
        auto& pen = draw();
        UiFrameInput frame;
        frame.panel_id = pen.bindings.pad;
        frame.run = history.run();
        frame.cursor.live = history.cursor().live;
        frame.can_evaluate = true;
        pen.prepare(frame, false);
        Pen::edit(pen, frame, evaluation, ink, action, 0);
        pen.accept_input(false);
        REQUIRE(pen.pixels().front() == ink);
    };
    edit('a', .25f, "stamp");
    SUBCASE("The model attaches") {
        run.session = "session/9";
        CHECK(draw().pixels().front() == .25f);
    }
    SUBCASE("A new run starts") {
        history.select_run("next");
        CHECK(draw().pixels().front() == .25f);
        run.session = "session/10";
        CHECK(draw().pixels().front() == .25f);
    }
    SUBCASE("Another instrument opens") {
        auto other = bp;
        cb::scope_evaluation_sources(other, "workspace", "another", 2);
        runtime.set_blueprint(other);
        CHECK(draw().pixels() == std::vector<float>(784));
        edit('b', .75f, "stamp");
        runtime.set_blueprint(bp);
        CHECK(draw().pixels().front() == .25f);
        runtime.set_blueprint(other);
        CHECK(draw().pixels().front() == .75f);
    }
    SUBCASE("A cleared pad stays clear") {
        edit('b', 0, "clear");
        history.select_run("next");
        CHECK(draw().pixels() == std::vector<float>(784));
    }
}

TEST_CASE("Live Stroke Evidence follows the run on a session page") {
    using Signal = RoutedPen::Signal;
    AttachedRun run;
    run.session = "session/9";
    run.now.attached = true;
    run.now.state = "running";
    auto opened = exemplar_test::open_test_session(blueprint_test::fresh_dir("stroke-session-page"), true);
    auto& session = *opened;
    session.set_run_control(&run);
    exemplar_test::invoke_ok(session, "blueprint.new");
    exemplar_test::invoke_ok(session, "blueprint.set_text", {{"text", instrument_text()}});
    auto& history = session.history();
    history.select_run("run");
    caliper_host::LiveCatalog::Options options;
    options.history = &history;
    auto catalog = std::make_shared<caliper_host::LiveCatalog>(options);
    REQUIRE(session.data_sources().set(cb::CatalogKind::live, catalog));
    caliper_live::Retention sink, next;
    catalog->connect_evaluations(sink, history.run());
    sink.evaluation({Signal::Connection, 9, {}, 0, 0, true});

    Surface surface;
    ImGui::GetIO().DisplaySize = {2400, 1300};
    caliper_host::BlueprintTextures textures;
    caliper_host::BlueprintRuntime runtime(textures, true);
    runtime.set_isolated(CALIPER_EXAMPLES_DIR "/mnist", true);
    auto document = session.publish_frame()->blueprint;
    REQUIRE(document);
    runtime.set_blueprint(document->resolved);
    bool building = false;
    std::size_t state_commands = 0;
    auto draw = [&] {
        for (auto& command : runtime.take_control_commands()) {
            state_commands += command.name == "state.set";
            const auto panel = command.source_panel;
            const auto number = command.window_command;
            auto answer = session.queue().submit(std::move(command));
            session.queue().drain();
            const auto result = answer.get();
            CHECK_MESSAGE(result.ok, result.error.message);
            runtime.note_command_answer(panel, number, &result);
        }
        const auto frame = session.publish_frame();
        REQUIRE(frame->graph->evaluations);
        if (building) runtime.set_frame_snapshot(frame->editor.blueprint, frame->editor.page);
        else runtime.set_frame_snapshot(frame->blueprint, frame->page);
        runtime.frame_includes(frame->completed);
        runtime.set_evaluations(building ? frame->editor.evaluations : frame->graph->evaluations,
                                [&](cb::EvaluationChange change) { change.apply(history); });
        surface.frame([&] {
            runtime.draw(ImRect({0, 0}, ImGui::GetIO().DisplaySize), {});
            return true;
        });
        return runtime.stroke_controller();
    };
    auto* pen = draw();
    REQUIRE(pen);
    const std::string pad = pen->bindings.pad;
    auto input = [&] {
        UiFrameInput frame;
        frame.panel_id = pad;
        frame.run = history.run();
        frame.cursor.live = history.cursor().live;
        frame.can_evaluate = true;
        pen->prepare(frame, false);
        return frame;
    };
    auto stroke = [&] { return input().props.at("stroke"); };
    Pen::edit(*pen, input(), 'a', .25f, "stamp", 0);
    pen->accept_input(false);
    auto sent = runtime.take_ui_commands();
    while (sent.empty()) {
        REQUIRE(draw() == pen);
        std::this_thread::yield();
        sent = runtime.take_ui_commands();
    }
    REQUIRE(sent.size() == 1);
    REQUIRE(sent.front().command.name == "run.eval");
    auto watch = std::make_shared<Watch>();
    pen->admitted(watch);
    watch->outcome.stamp = 5;
    watch->outcome.frame = full(id('a'), 5, 0, {}, false, 6);
    *sent.front().receipt = true;
    while (pen->ink()->result.empty()) {
        REQUIRE(draw() == pen);
        std::this_thread::yield();
    }
    draw();
    cb::blueprint::Reference answered;
    answered.kind = cb::blueprint::Reference::Kind::state;
    answered.target = "draw_evaluation";
    CHECK(session.values().value(answered) == id('a'));
    CHECK(stroke().at("request_full") == false);
    // A draw with no change sends no state.
    draw();
    state_commands = 0;
    draw();
    draw();
    CHECK(state_commands == 0);
    SUBCASE("No view arrives at the last step, and the frame states it") {
        run.now.step = 400;
        draw();
        // The pad can answer the permission in the same draw.
        const auto again = runtime.take_ui_commands();
        CHECK((stroke().at("request_full") == true || (again.size() == 1 && again.front().command.name == "run.eval")));
    }
    SUBCASE("The person opens Build and returns") {
        // Build can make a new controller. The drawing and its result stay, and the model gets no second request.
        for (const bool open : {true, false}) {
            CAPTURE(open);
            building = open;
            pen = draw();
            REQUIRE(pen);
            CHECK(pen->pixels().front() == .25f);
            CHECK(pen->ink()->result == id('a'));
            CHECK(stroke().at("request_full") == false);
        }
    }
    SUBCASE("panel.data gives no result of a cleared drawing") {
        const auto results = [&] {
            const auto answer = exemplar_test::invoke_ok(session, "panel.data", {{"panel", pad}});
            std::set<std::string> ids;
            for (const auto& source : answer.at("data").at("bound_sources"))
                if (source.contains("evaluation_id")) ids.insert(source.at("evaluation_id"));
            return ids;
        };
        // The catalog serves the newest packet of the model, as after its arrival.
        catalog->restore();
        draw();
        REQUIRE(results() == std::set{id('a')});
        Pen::edit(*pen, input(), 'a', 0, "clear", 0);
        pen->accept_input(false);
        draw();
        CHECK(results().empty());
        SUBCASE("in the same window") {}
        SUBCASE("after Build opened and closed") {
            for (const bool open : {true, false}) {
                building = open;
                pen = draw();
                REQUIRE(pen);
                CHECK(results().empty());
            }
        }
        SUBCASE("after another instrument was open") {
            runtime.set_blueprint({});
            CHECK(results().empty());
            runtime.set_blueprint(document->resolved);
            pen = draw();
            REQUIRE(pen);
            CHECK(results().empty());
        }
        SUBCASE("after a new model connected") {
            run.session = "session/10";
            pen = draw();
            REQUIRE(pen);
            CHECK(results().empty());
        }
        // The history keeps the result for its step.
        exemplar_test::invoke_ok(session, "cursor.set", {{"step", 5}, {"live", false}});
        CHECK(results() == std::set{id('a')});
    }
    SUBCASE("The model ends") {
        catalog->connect_evaluations(next, history.run());
        run.now.step = 400;
        draw();
        CHECK(stroke().at("connected") == false);
        CHECK(stroke().at("request_full") == false);
        CHECK(pen->problem().empty());
        CHECK(pen->pixels().front() == .25f);
    }
}

}  // namespace
