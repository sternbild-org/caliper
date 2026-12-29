// The controller of the Stroke Evidence instrument: the edits that it takes, the one request that it sends, and the
// receipt that ends the request.
#include "runtime/blueprint_runtime/stroke_evidence.h"

#include "runtime/blueprint_runtime/tests/stroke_test_data.h"
#include "runtime/blueprint_runtime/tests/stroke_test_pen.h"

#include <core/commands/command.h>
#include <core/commands/command_table.h>
#include <core/commands/queue.h>
#include <core/session/evaluation_frame.h>
#include <core/session/history.h>
#include <core/session/intervene_commands.h>
#include <core/session/page_ink.h>
#include <core/session/page_snapshot.h>
#include <core/session/resolve.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace caliper_host::stroke;
using namespace caliper_ui;
using namespace stroke_test;
namespace cb = caliper_builder;
using nlohmann::json;

TEST_CASE("Live Stroke Evidence reserves one request and coalesces motion through the original receipt") {
    Pen p(true);
    auto& pen = *p.control;
    const auto& group = p.group;
    p.begin();
    p.edit('a', .25f);
    pen.accept_input(false);
    REQUIRE(pen.gesture() == 1);
    auto first = pen.submit(group.pad);
    REQUIRE(first);
    CHECK_FALSE(pen.submit(group.evidence));
    auto watch = std::make_shared<Watch>();
    pen.admitted(watch);
    p.edit('b', .5f);
    pen.accept_input(false);
    p.edit('c', .75f, "release");
    pen.accept_input(false);
    CHECK(pen.gesture() == 0);
    CHECK(pen.submitted() == 1);
    CHECK(pen.active_revision() == 1);
    CHECK(pen.waiting_revision() == 3);
    CHECK_FALSE(pen.submit(group.pad));
    auto a = full(id('a'), 0, 0, {}, false, 6);
    p.history.append_view(group.full.catalog, 0, a);
    auto saved = History(group, p.history);
    SUBCASE("Data before control") {
        watch->outcome.stamp = 0;
        watch->outcome.frame = a;
        p.begin();
        CHECK(pen.wanted == pen.current);
        CHECK_FALSE(saved.at(0));
    }
    SUBCASE("Control before data") {
        *first->receipt = true;
        p.begin();
        CHECK(pen.wanted == pen.current);
        CHECK_FALSE(pen.submit(group.pad));
    }
    SUBCASE("A refusal releases the lane only at the terminal poll") {
        watch->outcome.error = "Delivery failed";
        p.begin();
        CHECK_FALSE(pen.submit(group.pad));
        CHECK(watch->retired);
        *first->receipt = false;
        p.begin();
        auto next = pen.submit(group.pad);
        REQUIRE(next);
        CHECK(next->command.evaluation_id == id('c'));
        CHECK_FALSE(saved.at(0));
        return;
    }
    watch->outcome.stamp = 0;
    watch->outcome.frame = a;
    *first->receipt = true;
    p.begin();
    REQUIRE(pen.current != pen.wanted);
    Controller::Placements pending;
    pen.stage(pending);
    CHECK_FALSE(watch->retired);
    CHECK_FALSE(saved.at(0));
    CHECK_FALSE(pen.submit(group.pad));
    auto candidate = p.input(group.evidence);
    REQUIRE(candidate.raw_sources.count("eval_reply"));
    CHECK(candidate.raw_sources.at("eval_reply").step == 0);
    CHECK(candidate.bound_sources.front().parent_evaluation.empty());
    CHECK(candidate.bound_sources.front().evaluation_id == id('a'));
    CHECK(p.input(group.evidence, true).raw_sources.empty());
    SUBCASE("An independent filter can return during preparation") {
        auto pool = p.input("pool_inspector");
        CHECK(pool.props["stroke"]["filter"] == false);
        pool.tensors["conv1_filters"] = {{32, 1, 3, 3}, "f32", std::vector<double>(32 * 9)};
        pool.bound_sources.push_back({"conv1_filters", "conv1_filters", caliper::SourceState::ready, 7});
        pen.prepare(pool, false);
        REQUIRE(pool.bound_sources.size() == 2);
        CHECK(pool.props["stroke"]["filter"] == true);
        CHECK(pool.bound_sources.back().step == 7);
        CHECK(pool.raw_sources.at("eval_result").step == 0);
        pool.tensors["conv1_filters"].truncated = true;
        pen.prepare(pool, false);
        REQUIRE(pool.bound_sources.size() == 1);
        CHECK(pool.props["stroke"]["filter"] == false);
        CHECK(pool.bound_sources.front().evaluation_id == id('a'));
        CHECK_FALSE(watch->retired);
    }
    SUBCASE("Scrub retains a valid completion without a second request") {
        p.scrub(0);
        REQUIRE(saved.at(0));
        CHECK(saved.at(0)->full->id == id('a'));
        CHECK(watch->retired);
        CHECK_FALSE(pen.submit(group.pad));
        CHECK(pen.waiting_revision() == 3);
    }
    SUBCASE("The subscription changes between preparation and the group vote") {
        watch->outcome.error = "View replaced";
        watch->outcome.frame = {};
        pen.stage(pending);
        CHECK(watch->retired);
        CHECK(pen.current == pen.wanted);
        CHECK_FALSE(saved.at(0));
        CHECK(pen.displayed_id().empty());
        CHECK_FALSE(pen.submit(group.pad));
        p.begin();
        auto next = pen.submit(group.pad);
        REQUIRE(next);
        CHECK(next->command.evaluation_id == id('c'));
    }
    SUBCASE("A Square release wins before promotion") {
        UiPanelDrawOutput out;
        out.state_writes = {{"square_size", 3.0}};
        pen.intake(p.input(group.evidence, true), out, -1);
        pen.stage(pending);
        CHECK(watch->retired);
        p.begin(3);
        auto next = pen.submit(group.pad);
        REQUIRE(next);
        CHECK(next->command.evaluation_id == id('c'));
        CHECK(next->command.args.at("expand").at("occlude").at("size") == 3);
        CHECK_FALSE(saved.at(0));
    }
    SUBCASE("Clear suppresses even a ready reply") {
        p.edit('d', 0, "clear", 0);
        pen.accept_input(false);
        pen.stage(pending);
        p.begin();
        CHECK(watch->retired);
        CHECK_FALSE(saved.at(0));
        CHECK_FALSE(pen.waiting_revision());
        CHECK_FALSE(pen.submit(group.pad));
        CHECK(pen.pixels().front() == 0);
    }
}

TEST_CASE("Live Stroke Evidence keeps the accepted ink through release, cancel and worker loss") {
    Pen p(true);
    auto& pen = *p.control;
    p.begin();
    p.edit('a', .25f);
    pen.accept_input(false);
    auto request = pen.submit(p.group.pad);
    REQUIRE(request);
    auto watch = std::make_shared<Watch>();
    pen.admitted(watch);
    p.edit('a', .25f, "release");
    pen.accept_input(false);
    CHECK_FALSE(pen.waiting_revision());
    CHECK(pen.gesture() == 0);
    SUBCASE("Restart does not repeat an unchanged endpoint") {
        auto a = full(id('a'), 0, 0, {}, false, 6);
        p.history.append_view(p.group.full.catalog, 0, a);
        watch->outcome.stamp = 0;
        watch->outcome.frame = a;
        *request->receipt = true;
        p.scrub(0);
        REQUIRE(watch->retired);
        pen.begin(nullptr, 6, true, true, false, 0);
        auto cursor = p.history.cursor();
        cursor.live = true;
        p.history.set_cursor(cursor);
        p.begin();
        CHECK_FALSE(pen.waiting_revision());
        CHECK(p.input(p.group.pad).props["stroke"]["request_full"] == false);
        return;
    }
    p.edit('b', .5f, "ink", 2);
    pen.accept_input(false);
    SUBCASE("A guard failure drops tentative ink") {
        p.edit('c', .75f, "ink", 2);
        pen.fail(p.group.pad);
        pen.accept_input(false);
        CHECK(pen.pixels().front() == .5f);
        CHECK(pen.gesture() == 0);
        CHECK(pen.waiting_revision() == 3);
        CHECK(p.input(p.group.pad).props["stroke"]["rasters"].empty());
    }
    SUBCASE("Cancel restores and requests the pre-gesture pixels") {
        p.edit('c', .25f, "cancel", 2);
        pen.accept_input(false);
        CHECK(watch->retired);
        CHECK(pen.pixels().front() == .25f);
        CHECK_FALSE(pen.submit(p.group.pad));
        *request->receipt = true;
        p.begin();
        auto next = pen.submit(p.group.pad);
        REQUIRE(next);
        CHECK(next->command.evaluation_id == id('c'));
        CHECK_FALSE(History(p.group, p.history).at(0));
    }
}

// A saved workspace keeps the pad that it pins, and that pad sends one gesture with its backup.
TEST_CASE("Live Stroke Evidence takes the edits of an earlier pad") {
    auto saved = instrument(true);
    for (auto& program : saved.programs)
        if (program.piece->name == "digit_draw_pad") program.piece->version = 8;
    Pen p(saved);
    REQUIRE_FALSE(p.group.pages);
    auto& pen = *p.control;
    p.begin();
    p.edit('a', .25f, "stamp", 0);
    pen.accept_input(false);
    p.edit('b', .5f, "ink", 1);
    pen.accept_input(false);
    CHECK(pen.gesture() == 1);
    const auto stroke = p.input(p.group.pad).props.at("stroke");
    CHECK(stroke.at("backup")[0] == .25f);
    CHECK_FALSE(stroke.contains("input"));
    p.edit('c', .75f, "ink", 1);
    pen.accept_input(false);
    CHECK(pen.pixels().front() == .75f);
    p.edit('d', .25f, "cancel", 1);
    pen.accept_input(false);
    CHECK(pen.pixels().front() == .25f);
    CHECK(pen.gesture() == 0);
    CHECK_FALSE(p.input(p.group.pad).props.at("stroke").contains("backup"));
}

TEST_CASE("Live Stroke Evidence gives the pad the input of a browser page until the ink has it") {
    Pen p(true);
    auto& pen = *p.control;
    p.begin();
    auto inputs = std::make_shared<cb::StrokeInputs>();
    const auto arrive = [&](std::uint64_t gesture, const char* action, std::vector<std::pair<double, double>> points, std::size_t total) {
        cb::StrokeInput input;
        input.serial = inputs->size() + 1;
        input.window = "page-a";
        input.gesture = gesture;
        input.action = action;
        input.radius = 1.95;
        input.points = std::move(points);
        input.total = total;
        inputs->push_back(std::move(input));
        pen.take_input(inputs);
    };
    const auto stroke = [&] { return p.input(p.group.pad).props.at("stroke"); };
    const json open = {{{"window", "page-a"}, {"gesture", 1}, {"x", 11}, {"y", 12}}};
    // The pad paints the input: its ink, the ink without each group of the strokes, and the last input that it has.
    const auto paint = [&](std::vector<float> rasters, const json& strokes, std::uint64_t serial, bool follow = false) {
        const auto frame = p.input(p.group.pad);
        UiCommandCall edit;
        edit.name = "stroke.edit";
        edit.args = {{"revision", pen.revision() + 1}, {"replaced", false}, {"strokes", strokes}, {"serial", serial}};
        edit.buffers["raw"] = Pen::buffer(rasters.front());
        for (std::size_t i = 1; i < rasters.size(); ++i) Pen::append(edit, rasters[i]);
        UiPanelDrawOutput out;
        out.commands.push_back(std::move(edit));
        if (follow) out.cursor_writes.emplace_back().live = true;
        const bool taken = pen.intake(frame, out, -1);
        pen.accept_input(!pen.follow.empty());
        return taken;
    };
    arrive(1, "ink", {{10, 12}}, 1);
    arrive(1, "ink", {{10.5, 12}, {11, 12}}, 3);
    const auto waiting = stroke().at("input");
    REQUIRE(waiting.size() == 2);
    CHECK(waiting[0].at("begins") == true);
    CHECK(waiting[1].at("begins") == false);
    CHECK(waiting[1].at("points") == json({10.5, 12.0, 11.0, 12.0}));
    CHECK(pen.page_ink().serial == 0);
    REQUIRE(paint({.5f, 0}, open, 2));
    CHECK(stroke().at("input").empty());
    CHECK(stroke().at("strokes") == open);
    CHECK(stroke().at("rasters")[0][0] == 0);
    auto ink = pen.page_ink();
    CHECK(ink.panel == p.group.pad);
    CHECK(ink.writable);
    CHECK(ink.pixels.front() == .5f);
    CHECK(ink.serial == 2);
    CHECK(ink.open == std::set<std::string>{"page-a"});
    CHECK(pen.gesture() == 0);   // the app window draws nothing itself

    SUBCASE("The next controller paints no input again") {
        p.control.emplace(p.group, p.history, pen.ink());
        p.begin();
        p.control->take_input(inputs);
        CHECK(p.control->page_ink().serial == 2);
        CHECK(p.control->page_ink().pixels.front() == .5f);
        CHECK(p.input(p.group.pad).props.at("stroke").at("input").empty());
    }
    SUBCASE("A cursor move closes the stroke, and its late points do not move the cursor back") {
        p.scrub(0);
        CHECK(pen.page_ink().open.empty());
        arrive(1, "ink", {{12, 12}}, 4);
        REQUIRE(stroke().at("input").size() == 1);
        CHECK(paint({.5f}, json::array(), 3));
        CHECK(pen.follow.empty());
        CHECK(pen.page_ink().serial == 3);
        CHECK(pen.pixels().front() == .5f);
        CHECK_FALSE(p.history.cursor().live);
        SUBCASE("The next stroke of the page follows to the live step") {
            arrive(2, "ink", {{12, 12}}, 1);
            REQUIRE(stroke().at("input").size() == 1);
            const json next = {{{"window", "page-a"}, {"gesture", 2}, {"x", 12}, {"y", 12}}};
            CHECK_FALSE(paint({.75f, .5f}, next, 4));   // new ink needs the live step
            CHECK(paint({.75f, .5f}, next, 4, true));
            CHECK(pen.page_ink().serial == 4);
            CHECK(pen.pixels().front() == .75f);
        }
    }
    SUBCASE("An edit that does not fit its strokes changes nothing") {
        arrive(1, "ink", {{12, 12}}, 4);
        CHECK_FALSE(paint({.75f}, open, 3));                  // a raster is missing
        CHECK_FALSE(paint({.75f, 0}, json::array(), 3));      // one is too many
        CHECK_FALSE(paint({.75f, 0}, open, 1));               // the ink has more input than this
        CHECK_FALSE(paint({1.5f, 0}, open, 3));
        CHECK(pen.pixels().front() == .5f);
        CHECK(stroke().at("input").size() == 1);
    }
}

TEST_CASE("Live Stroke Evidence keeps ink when admission fails and revokes a stopped worker") {
    Pen p(true);
    auto& pen = *p.control;
    p.begin();
    p.edit('a', .25f);
    pen.accept_input(false);
    REQUIRE(pen.submit(p.group.pad));
    pen.deferred(std::nullopt);
    CHECK(pen.submitted() == 0);
    auto retry = pen.submit(p.group.pad);
    REQUIRE(retry);
    CHECK(retry->command.evaluation_id == id('a'));
    pen.deferred(cb::EvaluationRoute{});
    CHECK(pen.problem() == cb::kLiveEvaluationUnsupported);
    CHECK(pen.pixels().front() == .25f);
    CHECK_FALSE(pen.submit(p.group.pad));
    p.edit('b', .5f);
    pen.accept_input(false);
    auto next = pen.submit(p.group.pad);
    REQUIRE(next);
    CHECK(next->command.evaluation_id == id('b'));
    auto watch = std::make_shared<Watch>();
    pen.admitted(watch);
    pen.begin(nullptr, 6, true, true, false, 0);
    CHECK(watch->retired);
    CHECK_FALSE(pen.waiting_revision());
    CHECK(pen.gesture() == 0);
    *next->receipt = true;
    p.begin();
    CHECK(pen.pixels().front() == .5f);
    CHECK(p.input(p.group.pad).props["stroke"]["request_full"] == true);
}

TEST_CASE("Live Stroke Evidence separates an absent stamp from step zero and rejects a mismatched input") {
    Pen p(true);
    auto& pen = *p.control;
    p.begin();
    p.edit('a', .25f);
    pen.accept_input(false);
    auto request = pen.submit(p.group.pad);
    REQUIRE(request);
    auto watch = std::make_shared<Watch>();
    pen.admitted(watch);
    *request->receipt = true;
    SUBCASE("No stamp") {
        watch->outcome.frame = full(id('a'), -1, 0, {}, false, 6);
        p.begin();
        auto input = p.input(p.group.evidence);
        REQUIRE(input.raw_sources.count("eval_reply"));
        CHECK_FALSE(input.bound_sources.front().step);
        p.history.append_view(p.group.full.catalog, 0, full(id('b'), 0, 1, {}, false, 6));
        p.scrub(0);
        CHECK(watch->retired);
        CHECK_FALSE(History(p.group, p.history).at(0));
        return;
    }
    SUBCASE("Mismatched stamp") {
        watch->outcome.stamp = 0;
        watch->outcome.frame = full(id('a'), 1, 0, {}, false, 6);
    }
    SUBCASE("Mismatched image") {
        watch->outcome.stamp = 0;
        watch->outcome.frame = full(id('a'), 0, 1, {}, false, 6);
    }
    p.begin();
    CHECK(watch->retired);
    CHECK_FALSE(pen.problem().empty());
    CHECK_FALSE(pen.submit(p.group.pad));
    CHECK(p.input(p.group.pad).raw_sources.empty());
}

TEST_CASE("Stroke Evidence keeps the original poll and receipt through a full queue") {
    Pen p;
    p.begin();
    p.edit('a', 0.25f);
    p.control->accept_input(false);
    const auto flight = p.control->submit(p.group.pad);
    REQUIRE(flight);
    const auto& receipt = flight->receipt;
    cb::CommandRegistry registry;
    int starts = 0;
    const auto* eval = cb::find_command_descriptor("run.eval");
    REQUIRE(eval);
    bool refuse_poll = false;
    REQUIRE(registry.add(*eval, [&](const cb::CommandContext& ctx) {
        const bool start = !ctx.invocation.args.contains("request_id");
        if (start) ++starts;
        if (refuse_poll) return cb::CommandOutput::fail(cb::Error("interpret.refused", "Refused.", ""));
        return cb::CommandOutput::ok({{"pending", start}, {"request_id", 17}, {"result", nullptr}});
    }).ok());
    cb::CommandQueue::Options options;
    options.max_waiting = 1;
    cb::CommandQueue queue(registry, options);
    cb::CommandInvocation poll;
    poll.name = "run.eval";
    auto initial = poll;
    initial.args = flight->command.args;
    initial.buffers = flight->command.buffers;
    auto result = queue.submit(initial);
    REQUIRE(queue.drain() == 1);
    REQUIRE(advance_evaluation(poll, receipt, result.get()));
    cb::CommandInvocation other;
    other.name = "history.list";
    queue.submit(other);
    auto refused = queue.submit(poll);
    REQUIRE(queue.drain() == 1);
    const auto full_queue = refused.get();
    REQUIRE(full_queue.error.code == "command.queue_full");
    REQUIRE(advance_evaluation(poll, receipt, full_queue));
    CHECK_FALSE(receipt->has_value());
    CHECK(poll.args == json({{"request_id", 17}}));
    auto unissued = std::make_shared<std::optional<bool>>();
    CHECK_FALSE(advance_evaluation(initial, unissued, full_queue));
    CHECK(*unissued == false);
    CHECK_FALSE(advance_evaluation(poll, {}, full_queue));

    p.history.append_view(p.group.full.catalog, 10, full('a', 10));
    p.control->begin(nullptr, 6, true, false, false, 2);
    CHECK(p.control->work_id().empty());
    result = queue.submit(poll);
    SUBCASE("The original evaluation succeeds") {
        REQUIRE(queue.drain() == 1);
        CHECK_FALSE(advance_evaluation(poll, receipt, result.get()));
        CHECK(*receipt == true);
        p.begin();
        CHECK(p.control->work_id() == id('a'));
    }
    SUBCASE("A terminal result ends the watch") {
        SUBCASE("Shutdown") { queue.shutdown(cb::End(cb::EndReason::shutdown, "The test closed the queue.")); }
        SUBCASE("Refusal") {
            refuse_poll = true;
            REQUIRE(queue.drain() == 1);
        }
        CHECK_FALSE(advance_evaluation(poll, receipt, result.get()));
        CHECK(*receipt == false);
    }
    CHECK(starts == 1);
}

TEST_CASE("Stroke Evidence drains A while held and retains B as separate work") {
    Pen p;
    const auto& group = p.group;
    auto& pen = *p.control;
    p.begin();
    p.edit('a', 0.25f);
    pen.accept_input(false);
    auto a = pen.submit(group.pad);
    REQUIRE(a);
    p.history.append_view(group.full.catalog, 10, full('a', 10));
    *a->receipt = true;
    p.begin();
    auto evidence = p.input(group.evidence);
    CHECK(evidence.raw_sources.empty());
    CHECK(evidence.props["stroke"]["work"]["id"] == id('a'));
    UiPanelDrawOutput out;
    out.commands.push_back(Pen::request('c', 'a'));
    pen.intake(evidence, out, -1);
    auto child = pen.submit(group.evidence);
    REQUIRE(child);
    p.edit('b', 0.5f);
    pen.accept_input(false);
    auto b = pen.submit(group.pad);
    REQUIRE(b);
    p.history.append_view(group.full.catalog, 10, full('b', 10));
    *b->receipt = true;
    p.begin();
    CHECK(pen.work_id() == id('b'));
    p.scrub(10);
    REQUIRE_FALSE(p.history.cursor().live);
    p.history.append_view(group.scores.catalog, 14, scores('c', 'a', 14));
    cb::DataSources sources;
    REQUIRE(sources.set(cb::CatalogKind::live, std::make_shared<exemplar_test::SyntheticMnistLiveSource>()));
    cb::ChainContext held_at_reply{nullptr, &p.history, 14, false};
    const auto pending = cb::panel_generation(p.bp, group.evidence, sources, &held_at_reply);
    *child->receipt = true;
    p.begin();
    CHECK(cb::panel_generation(p.bp, group.evidence, sources, &held_at_reply) != pending);
    CHECK(p.input(group.evidence).props["stroke"]["missing"] == true);
    CHECK_FALSE(pen.submit(group.evidence));
    p.scrub(14);
    auto held = p.input(group.evidence);
    REQUIRE(held.raw_sources.count("eval_reply"));
    CHECK(held.raw_sources.at("eval_result").step == 10);
    CHECK(held.raw_sources.at("eval_reply").step == 14);
    CHECK(held.bound_sources.front().parent_evaluation == id('a'));
    CHECK_FALSE(held.props["stroke"].contains("work"));
    p.edit('d', 0.75f);
    REQUIRE(pen.follow.size() == 1);
    CHECK_FALSE(pen.submit(group.pad));
    CHECK_FALSE(pen.submit(group.evidence));
    auto cursor = p.history.cursor();
    cursor.live = true;
    p.history.set_cursor(cursor);
    pen.accept_input(true);
    CHECK_FALSE(pen.submit(group.pad));
    p.begin();
    auto restored = p.input(group.pad);
    CHECK(restored.props["stroke"]["pixels"][0] == 0.75);
    CHECK(restored.props["stroke"]["revision"] == 3);
    CHECK(restored.props["stroke"]["request_full"] == true);
    evidence = p.input(group.evidence);
    CHECK(evidence.props["stroke"]["work"]["id"] == id('b'));
    CHECK(evidence.props["stroke"]["work"]["values"][0] == 1);
    CHECK(evidence.raw_sources.at("eval_reply").step == 14);
    out.state_writes = {{"square_size", 3.0}};
    pen.intake(evidence, out, -1);
    REQUIRE(pen.writes.size() == 1);
    p.begin(3);
    CHECK(p.input(group.evidence).props["stroke"]["work"]["id"] == id('b'));
}

TEST_CASE("Stroke Evidence keeps same-gesture replies eligible and drops replies superseded by Center") {
    Pen p;
    auto& pen = *p.control;
    const auto& group = p.group;
    Controller::Placements places;
    auto request_scores = [&](char name, char parent) {
        UiPanelDrawOutput out;
        out.commands = {Pen::request(name, parent)};
        pen.intake(p.input(group.evidence), out, -1);
        auto request = pen.submit(group.evidence);
        REQUIRE(request);
        return request;
    };
    auto retained = [&](int step) {
        History reopened(group, p.history);
        reopened.refresh(group);
        return reopened.at(step);
    };

    p.begin();
    p.edit('a', 0.25f);
    pen.accept_input(false);
    auto a = pen.submit(group.pad);
    REQUIRE(a);
    p.history.append_view(group.full.catalog, 10, full('a', 10));
    *a->receipt = true;
    p.begin();
    auto c = request_scores('c', 'a');
    p.history.append_view(group.scores.catalog, 14, scores('c', 'a', 14));
    *c->receipt = true;
    p.begin();

    SUBCASE("Newer ink in the same gesture keeps the completed segment") {
        p.edit('b', 0.5f);
        pen.accept_input(false);
        pen.stage(places);
        const auto pair = retained(14);
        REQUIRE(pair);
        CHECK(pair->scores.id == id('c'));
    }
    SUBCASE("Center suppresses the completed segment before the display vote") {
        p.edit('b', 0.5f, "center", 0);
        pen.accept_input(false);
        pen.stage(places);
        CHECK(p.input(group.evidence).raw_sources.empty());
        CHECK_FALSE(retained(14));

        p.begin();
        auto b = pen.submit(group.pad);
        REQUIRE(b);
        p.history.append_view(group.full.catalog, 16, full('b', 16));
        *b->receipt = true;
        p.begin();
        auto d = request_scores('d', 'b');
        p.history.append_view(group.scores.catalog, 18, scores('d', 'b', 18));
        *d->receipt = true;
        p.begin();
        pen.stage(places);
        const auto pair = retained(18);
        REQUIRE(pair);
        CHECK(pair->scores.id == id('d'));
    }
}

TEST_CASE("Stroke Evidence keeps an empty accepted history across retirement and a run switch") {
    Pen p;
    const auto& group = p.group;
    auto& history = p.history;
    history.select_run("R");
    p.begin();
    p.edit('a', 0.25f);
    p.control->accept_input(false);
    auto parent = p.control->submit(group.pad);
    REQUIRE(parent);
    history.append_view(group.full.catalog, 10, full('a', 10));
    SUBCASE("Only the full request left the controller") {
        history.append_view(group.scores.catalog, 14, scores('c', 'a', 14));
    }
    SUBCASE("The scores arrived without a terminal receipt") {
        *parent->receipt = true;
        p.begin();
        UiPanelDrawOutput out;
        auto child = Pen::request('c', 'a');
        child.evaluation_run = "R";
        out.commands.push_back(child);
        p.control->intake(p.input(group.evidence), out, -1);
        REQUIRE(p.control->submit(group.evidence));
        history.append_view(group.scores.catalog, 14, scores('c', 'a', 14));
    }
    history.select_run("S");
    p.control.reset();
    history.append_view(group.full.catalog, 10, full('b', 10));
    history.append_view(group.scores.catalog, 14, scores('d', 'b', 14));
    p.control.emplace(group, history);
    p.begin();
    CHECK(p.input(group.evidence).bound_sources.front().evaluation_id == id('d'));
    history.select_run("R");
    p.control.emplace(group, history);
    REQUIRE(history.evaluation_at(group.scores.catalog, 14));
    p.begin();
    CHECK(p.input(group.evidence).raw_sources.empty());
    history.append_view(group.scores.catalog, 14, scores('c', 'a', 14));
    p.scrub(14);
    CHECK(p.input(group.evidence).raw_sources.empty());
    CHECK(p.input(group.evidence).props["stroke"]["missing"] == true);
}

TEST_CASE("Stroke Evidence accepts integral controls once and keeps viewer actions local") {
    Pen p;
    auto& pen = *p.control;
    p.begin();
    auto viewer = p.input(p.group.evidence, true, true);
    UiPanelDrawOutput out;
    out.state_writes = {{"target_class", 3.0}, {"square_size", 1.0}};
    out.commands = {Pen::request('c', 'a')};
    CHECK(pen.intake(viewer, out, -1));
    CHECK(out.state_writes.empty());
    CHECK(out.commands.empty());
    CHECK(pen.writes.empty());
    CHECK_FALSE(pen.submit(p.group.evidence));
    p.begin();
    CHECK(p.input(p.group.evidence, true, true).states["target_class"] == 3);
    out.state_writes = {{"target_class", -1.0}, {"square_size", 5.0}, {"target_class", 1.5}};
    pen.intake(p.input(p.group.evidence), out, -1);
    REQUIRE(pen.writes.size() == 2);
    CHECK(pen.writes.front().value == -1);
    CHECK(pen.writes.back().value == 5);
    CHECK(pen.invalidated);
    p.begin(5);
    CHECK(pen.writes.empty());
}

TEST_CASE("Stroke Evidence compares a target class with the value that its window asked for") {
    Pen p;
    auto& pen = p.control.emplace(p.group, [](cb::EvaluationChange) {});
    auto page = std::make_shared<cb::PageFrame>();
    page->run = p.history.run();
    page->cursor = p.history.cursor();
    page->states = {{"target_class", -1}};
    auto frame = std::make_shared<cb::EvaluationFrame>();
    frame->page = page;
    frame->epoch = p.history.epoch();
    for (const auto& name : {p.group.full.catalog, p.group.scores.catalog})
        frame->lanes[name].history = cb::AcceptedEvaluations::snapshot(p.history, name);
    pen.bind(frame);
    p.begin();
    std::shared_ptr<cb::EvaluationFrame> arrives;
    // A press on `value` in a picture that shows the target `shown`. The window has the target `now`.
    const auto press = [&](int shown, int now, int value) {
        auto input = p.input(p.group.evidence);
        input.states["target_class"] = shown;
        UiPanelDrawOutput out;
        out.state_writes = {{"target_class", value}};
        if (arrives) pen.bind(arrives);
        pen.intake(input, out, -1, nullptr, now);
        return !std::exchange(pen.writes, {}).empty();
    };
    CHECK(press(-1, -1, 3));
    // The command of the first press waits, thus the published frame still has the value -1.
    CHECK(press(3, 3, 5));
    // The picture is older than the first press.
    CHECK_FALSE(press(-1, 3, 5));
    // The frame with the first press arrives between the draw of the picture and the intake of the second press.
    auto next = std::make_shared<cb::EvaluationFrame>(*frame);
    auto later = std::make_shared<cb::PageFrame>(*page);
    later->states["target_class"] = 3;
    next->page = later;
    arrives = next;
    CHECK(press(3, 3, 5));
}

TEST_CASE("Stroke Evidence stops the progress bar when only the stopped panel needs scores") {
    Pen p;
    auto& pen = *p.control;
    pen.begin(nullptr, 6, true, false, true, 0);
    p.edit('a', 0.25f);
    pen.accept_input(false);
    const auto parent = pen.submit(p.group.pad);
    REQUIRE(parent);
    CHECK(pen.updating());
    p.history.append_view(p.group.full.catalog, 10, full('a', 10));
    *parent->receipt = true;
    pen.begin(nullptr, 6, true, false, true, 0);
    CHECK_FALSE(p.input(p.group.pad).props["stroke"]["updating"].get<bool>());
    CHECK_FALSE(p.input(p.group.evidence).props["stroke"].contains("work"));
    p.begin();
    CHECK(pen.updating());
    CHECK(p.input(p.group.evidence).props["stroke"]["work"]["id"] == id('a'));
}

TEST_CASE("Stroke Evidence drops superseded scores and a held edit after a second scrub") {
    Pen p;
    auto& pen = *p.control;
    p.begin();
    p.edit('a', 0.25f);
    pen.accept_input(false);
    auto a = pen.submit(p.group.pad);
    REQUIRE(a);
    p.history.append_view(p.group.full.catalog, 10, full('a', 10));
    *a->receipt = true;
    p.begin();
    UiPanelDrawOutput out;
    out.commands = {Pen::request('c', 'a')};
    pen.intake(p.input(p.group.evidence), out, -1);
    auto c = pen.submit(p.group.evidence);
    REQUIRE(c);
    out.state_writes = {{"square_size", 3.0}};
    pen.intake(p.input(p.group.evidence), out, -1);
    p.history.append_view(p.group.scores.catalog, 14, scores('c', 'a', 14));
    *c->receipt = true;
    p.begin(3);
    const auto evidence = p.input(p.group.evidence);
    CHECK(evidence.raw_sources.empty());
    CHECK(evidence.props.at("stroke").at("work").at("size") == 3);
    p.scrub(10);
    p.edit('b', 0.5f);
    REQUIRE_FALSE(pen.follow.empty());
    p.scrub(14);
    CHECK(pen.follow.empty());
    pen.accept_input(false);
    CHECK(p.input(p.group.pad).props["stroke"]["pixels"][0] == 0.25);
    CHECK(p.input(p.group.evidence).raw_sources.empty());
    CHECK_FALSE(pen.submit(p.group.pad));
    CHECK_FALSE(pen.submit(p.group.evidence));
}

}  // namespace
