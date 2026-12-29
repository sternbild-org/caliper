// The ink of the pad while the model moves from step to step, for a replay and for a session page.
#include "compute/live/live_source.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/catalog_providers/live_catalog.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_live.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/stroke_test_data.h"
#include "runtime/blueprint_runtime/tests/stroke_test_pen.h"
#include "runtime/blueprint_runtime/tests/stroke_test_surface.h"

#include <core/session/evaluation_frame.h>
#include <core/session/history.h>
#include <core/session/intervene_commands.h>
#include <core/session/resolve.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <optional>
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

// The pad and the model of one instrument. The pad answers an open request as the piece does on its next
// draw, and the model answers at the step that the test gives.
// A replay reads its own history. A session page reads a published frame and sends each accepted pair back.
struct ReplayInput { static constexpr bool framed = false; };
struct FrameInput { static constexpr bool framed = true; };

template <class Input>
struct FollowingPen : Pen {
    Surface surface;
    std::vector<cb::EvaluationChange> changes;
    UiPanelHost pad{UiPanelHost::Mode::Live};
    std::optional<std::int64_t> run_step;
    std::optional<Request> sent;
    std::shared_ptr<Watch> watch;

    FollowingPen() : Pen(true) {
        open({});
        pad.set_piece(group.pad, group.pad, R"luau(
return { draw = function(ctx: UiContext)
    canvas.begin("marker", 120, 90)
    canvas.rect_filled(10, 10, 80, 40, 0xFF228844)
    canvas.finish()
end }
)luau");
        draw();
    }

    void open(std::optional<Ink> ink) {
        if constexpr (Input::framed)
            control.emplace(group, [this](cb::EvaluationChange change) { changes.push_back(std::move(change)); }, std::move(ink));
        else control.emplace(group, history, std::move(ink));
    }
    void draw() {
        if constexpr (Input::framed) {
            for (auto& change : std::exchange(changes, {})) change.apply(history);
            control->bind(evaluation_frame({true, true, 9, 5}));
        }
        control->begin(nullptr, 6, true, false, false, 0, run_step);
    }
    // Draws the pad until it shows the selected result.
    void show() {
        const auto frame = [&] {
            draw();
            Controller::Placements places;
            auto& place = places[group.pad];
            place.current = control->current;
            auto now = input(group.pad);
            now.frame = ImGui::GetFrameCount();
            auto out = UiLivePanel::draw_linked(pad, {12, 12}, {232, 210}, now, {}, place);
            control->stage(places);
            place.commit(out, input(group.pad));
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return control->current == control->wanted;
        };
        while (!surface.frame(frame)) std::this_thread::yield();
    }
    void stream(int step) { history.append_view("live:conv1.filters", step, blueprint_test::f32("", "", {1}, {0}).tensor); }
    json stroke() { return input(group.pad).props.at("stroke"); }
    bool asks() {
        draw();
        return stroke().at("request_full") == true;
    }
    std::string shown(const std::string& panel) {
        const auto frame = input(panel);
        return frame.bound_sources.empty() ? std::string{} : frame.bound_sources.front().evaluation_id;
    }

    void submit() {
        sent = control->submit(group.pad);
        REQUIRE(sent);
        watch = std::make_shared<Watch>();
        control->admitted(watch);
    }
    void stamp(char name, float value) {
        edit(name, value, "stamp", 0);
        control->accept_input(false);
        draw();
        submit();
    }
    void send(char name) {
        const auto frame = input(group.pad);
        UiPanelDrawOutput out;
        out.commands.push_back(full_request(frame, name));
        control->intake(frame, out, -1);
        submit();
    }
    void arrive(int step) {
        const char name = sent->command.evaluation_id.front();
        watch->outcome.stamp = step;
        watch->outcome.frame = full(id(name), step, static_cast<float>(name - 'a'), {}, false, 6);
        *sent->receipt = true;
    }
    void answer(int step) {
        arrive(step);
        show();
        REQUIRE(watch->retired);
    }
    void live() {
        auto cursor = history.cursor();
        cursor.live = true;
        history.set_cursor(cursor);
        draw();
    }
    void reopen(std::optional<Ink> ink) {
        open(std::move(ink));
        show();
    }
};

TEST_CASE_TEMPLATE("Live Stroke Evidence follows the steps of the model with the same ink", Input, ReplayInput, FrameInput) {
    FollowingPen<Input> p;
    CHECK_FALSE(p.asks());
    p.stream(4);
    CHECK_FALSE(p.asks());   // an empty pad sends nothing at any step
    p.stamp('a', .25f);
    p.stream(5);
    CHECK_FALSE(p.asks());
    p.answer(5);
    CHECK_FALSE(p.asks());   // the result has the newest step
    p.stream(9);
    REQUIRE(p.asks());
    // The shown result stays correct for its step, thus nothing marks it as old.
    CHECK_FALSE(p.control->updating());
    CHECK(p.stroke().at("updating") == false);
    CHECK_FALSE(p.control->waiting_revision());
    p.send('b');
    CHECK_FALSE(p.control->updating());
    p.stream(12);
    CHECK_FALSE(p.asks());   // one request at a time
    SUBCASE("The reply permits the next request") {
        p.answer(13);
        CHECK(p.control->pixels().front() == .25f);
        CHECK(p.shown(p.group.evidence) == id('b'));
        CHECK_FALSE(p.asks());
        // No view arrives at the last step. The run states it.
        p.run_step = 400;
        REQUIRE(p.asks());
        p.send('c');
        p.answer(400);
        CHECK(p.shown(p.group.evidence) == id('c'));
        CHECK_FALSE(p.asks());
        CHECK_FALSE(p.asks());
        CHECK(p.control->submitted() == 3);
    }
    SUBCASE("A result before the newest step causes no second request for that step") {
        p.answer(11);
        REQUIRE(p.asks());   // step 12 arrived after the request
        p.send('c');
        p.answer(11);
        CHECK_FALSE(p.asks());
        p.stream(13);
        CHECK(p.asks());
    }
    SUBCASE("A result in preparation marks no update") {
        p.arrive(13);
        p.draw();
        REQUIRE(p.control->current != p.control->wanted);
        CHECK_FALSE(p.control->preparing());
        CHECK_FALSE(p.control->updating());
        CHECK_FALSE(p.asks());
    }
    SUBCASE("A held cursor sends nothing") {
        p.answer(13);
        p.stream(20);
        p.scrub(5);
        p.show();
        CHECK(p.shown(p.group.evidence) == id('a'));
        CHECK_FALSE(p.asks());
        p.live();
        p.show();
        CHECK(p.asks());
    }
    SUBCASE("New ink marks an update") {
        p.edit('d', .5f, "stamp", 0);
        p.control->accept_input(false);
        CHECK(p.control->updating());
        CHECK(p.control->waiting_revision() == 2);
    }
    SUBCASE("A cleared pad sends nothing") {
        p.edit('d', 0, "clear", 0);
        p.control->accept_input(false);
        *p.sent->receipt = true;
        p.stream(20);
        CHECK_FALSE(p.asks());
        CHECK_FALSE(p.control->submit(p.group.pad));
    }
}

TEST_CASE_TEMPLATE("Live Stroke Evidence gives the ink of a closed controller to the next one", Input, ReplayInput, FrameInput) {
    FollowingPen<Input> p;
    CHECK_FALSE(p.control->ink());   // an untouched pad keeps nothing
    p.stamp('a', .25f);
    CHECK(p.control->ink()->result.empty());
    p.answer(5);
    auto ink = p.control->ink();
    REQUIRE(ink);
    CHECK(ink->result == id('a'));
    CHECK(ink->pixels.front() == .25f);
    SUBCASE("The same run shows the result again and follows the next step") {
        p.reopen(ink);
        CHECK(p.control->pixels().front() == .25f);
        CHECK(p.shown(p.group.evidence) == id('a'));
        CHECK_FALSE(p.control->updating());
        CHECK_FALSE(p.asks());
        p.stream(9);
        CHECK(p.asks());
    }
    SUBCASE("Another run evaluates the ink and shows no result of the last run") {
        p.history.select_run("next");
        p.reopen(ink);
        CHECK(p.control->pixels().front() == .25f);
        CHECK(p.shown(p.group.evidence).empty());
        REQUIRE(p.asks());
        p.send('b');
        p.answer(1);
        CHECK(p.shown(p.group.evidence) == id('b'));
    }
    SUBCASE("Ink with no result yet keeps the older result as previous") {
        p.edit('b', .5f, "stamp", 0);
        p.control->accept_input(false);
        ink = p.control->ink();
        REQUIRE(ink);
        CHECK(ink->result.empty());
        p.reopen(ink);
        CHECK(p.control->pixels().front() == .5f);
        CHECK(p.control->updating());
        CHECK(p.asks());
    }
    SUBCASE("New ink after a clear shows no result of the removed drawing") {
        p.edit('b', 0, "clear", 0);
        p.control->accept_input(false);
        p.draw();
        REQUIRE(p.shown(p.group.evidence).empty());
        p.edit('c', .5f, "stamp", 0);
        p.control->accept_input(false);
        p.draw();
        REQUIRE(p.shown(p.group.evidence).empty());
        p.reopen(p.control->ink());
        CHECK(p.control->pixels().front() == .5f);
        CHECK(p.shown(p.group.evidence).empty());
        CHECK(p.asks());
    }
    SUBCASE("A cleared pad stays clear") {
        p.edit('b', 0, "clear", 0);
        p.control->accept_input(false);
        ink = p.control->ink();
        REQUIRE(ink);
        p.reopen(ink);
        p.stream(9);
        CHECK(p.control->pixels() == std::vector<float>(784));
        CHECK(p.shown(p.group.evidence).empty());
        CHECK_FALSE(p.asks());
    }
    SUBCASE("A controller that never drew gives the ink on") {
        p.open(ink);
        const auto kept = p.control->ink();
        REQUIRE(kept);
        CHECK(kept->result == id('a'));
        CHECK(kept->pixels.front() == .25f);
    }
}

TEST_CASE_TEMPLATE("Live Stroke Evidence keeps the ink and sends nothing with no model", Input, ReplayInput, FrameInput) {
    using Signal = RoutedPen::Signal;
    Pen p(true);
    if constexpr (Input::framed)
        p.control.emplace(p.group, [&p](cb::EvaluationChange change) { change.apply(p.history); });
    auto& pen = *p.control;
    cb::DataSources sources;
    auto catalog = std::make_shared<caliper_host::LiveCatalog>();
    REQUIRE(sources.set(cb::CatalogKind::live, catalog));
    const auto route = [&] {
        return cb::evaluation_route(&sources, cb::evaluation_lane(p.bp.evaluation_owner, "", false));
    };
    auto draw = [&] {
        if constexpr (Input::framed) pen.bind(p.evaluation_frame(route()));
        pen.begin(Input::framed ? nullptr : &sources, 6, true, false, false, 0);
        return p.input(p.group.pad).props.at("stroke");
    };
    CHECK(draw().at("connected") == false);
    p.edit('a', .25f, "stamp", 0);
    pen.accept_input(false);
    CHECK_FALSE(pen.submit(p.group.pad));
    auto stroke = draw();
    CHECK(stroke.at("request_full") == false);
    CHECK(pen.problem().empty());
    CHECK(pen.pixels().front() == .25f);
    caliper_live::Retention sink;
    catalog->connect_evaluations(sink, p.history.run());
    sink.evaluation({Signal::Connection, 9, {}, 0, 0, true});
    stroke = draw();
    CHECK(stroke.at("connected") == true);
    CHECK(stroke.at("request_full") == true);
    SUBCASE("A model without full occlusion states its refusal") {
        sink.evaluation({Signal::Connection, 10, {}, 0, 0, false});
        CHECK(draw().at("connected") == true);
        p.edit('b', .5f, "stamp", 0);
        pen.accept_input(false);
        draw();
        REQUIRE(pen.submit(p.group.pad));
        pen.deferred(route());
        CHECK(pen.problem() == cb::kLiveEvaluationUnsupported);
    }
    SUBCASE("The end of the model during a request states no problem") {
        p.edit('b', .5f, "stamp", 0);
        pen.accept_input(false);
        draw();
        auto sent = pen.submit(p.group.pad);
        REQUIRE(sent);
        auto watch = std::make_shared<Watch>();
        pen.admitted(watch);
        caliper_live::Retention next;
        catalog->connect_evaluations(next, p.history.run());
        watch->outcome.error = "The model closed.";
        *sent->receipt = false;
        CHECK(draw().at("request_full") == false);
        CHECK(pen.problem().empty());
        CHECK(pen.pixels().front() == .5f);
        next.evaluation({Signal::Connection, 10, {}, 0, 0, true});
        CHECK(draw().at("request_full") == true);
    }
}

}  // namespace
