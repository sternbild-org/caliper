// The route of an evaluation and its watch: a refusal ends with a new subscription or a free watch slot, and the history
// takes a result only when the controller accepts it.
#include "compute/live/live_source.h"
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/catalog_providers/live_catalog.h"

#include "runtime/blueprint_runtime/tests/stroke_test_data.h"
#include "runtime/blueprint_runtime/tests/stroke_test_pen.h"

#include <core/session/evaluation_frame.h>
#include <core/session/history.h>
#include <core/session/intervene_commands.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {
using namespace caliper_host::stroke;
using namespace caliper_ui;
using namespace stroke_test;
namespace cb = caliper_builder;
using nlohmann::json;

TEST_CASE("Live Stroke Evidence recovers only on a different open subscription") {
    using Signal = RoutedPen::Signal;
    RoutedPen p;
    auto wire = p.issue();
    p.sink.evaluation({Signal::Pending, 9, p.name, 1, 4});
    p.sink.evaluation({Signal::Open, 9, p.name, 1, 4});
    SUBCASE("A refusal on the first offer does not trigger another request") {
        wire->finish(false, "Refused");
        *p.receipt = false;
        p.poll();
        CHECK_FALSE(p.needs_input());
        p.poll();
        CHECK_FALSE(p.needs_input());
        CHECK(p.control->submitted() == 1);
        return;
    }
    wire->finish(true, {});
    p.sink.evaluation({Signal::Removed, 9, p.name, 1, 4});
    const Signal pending{Signal::Pending, 9, p.name, 2, 5};
    SUBCASE("The replacement opens before the first failure poll") {
        p.sink.evaluation(pending);
    }
    SUBCASE("Removal and a pending subscription alone cannot release the ink") {
        *p.receipt = true;
        p.poll();
        CHECK_FALSE(p.needs_input());
        p.sink.evaluation(pending);
        p.poll();
        CHECK_FALSE(p.needs_input());
    }
    p.sink.evaluation({Signal::Open, 9, p.name, 2, 5});
    *p.receipt = true;
    p.poll();
    CHECK(p.control->pixels().front() == .25f);
    CHECK(p.control->problem().empty());
    REQUIRE(p.needs_input());
    CHECK(p.control->submitted() == 1);
    UiPanelDrawOutput out;
    auto fresh = Pen::request('a');
    fresh.args = p.inv.args;
    fresh.evaluation_run = p.history.run();
    fresh.evaluation_id = id('b');
    out.commands.push_back(fresh);
    p.control->intake(p.input(p.group.pad), out, -1);
    auto next = p.control->submit(p.group.pad);
    REQUIRE(next);
    CHECK(next->command.evaluation_id == id('b'));
    CHECK_FALSE(p.control->submit(p.group.pad));
}

TEST_CASE("Live Stroke Evidence resumes the newest edit when a watch slot clears") {
    using Signal = RoutedPen::Signal;
    RoutedPen p;
    p.sink.evaluation({Signal::Pending, 9, p.name, 1, 4});
    p.sink.evaluation({Signal::Open, 9, p.name, 1, 4});
    const auto route = cb::evaluation_route(&p.sources, p.lane);
    REQUIRE(route.available);
    std::vector<std::shared_ptr<cb::EvaluationWatch>> occupied;
    for (std::size_t i = 0; i < caliper_live::kMaxInterpretations; ++i) {
        auto other = p.inv;
        other.evaluation_owner = "other" + std::to_string(i);
        occupied.push_back(cb::watch_evaluation(&p.sources, other));
        REQUIRE(occupied.back());
    }
    CHECK_FALSE(cb::watch_evaluation(&p.sources, p.inv));
    const auto blocked = cb::evaluation_route(&p.sources, p.lane);
    CHECK_FALSE(blocked.available);
    p.control->deferred(blocked);
    p.poll();
    CHECK_FALSE(p.control->submit(p.group.pad));
    p.edit('b', .5f);
    p.control->accept_input(false);
    REQUIRE(p.control->submit(p.group.pad));
    p.control->deferred(cb::evaluation_route(&p.sources, p.lane));
    CHECK(p.control->submitted() == 0);
    occupied.back()->retire();
    p.poll();
    CHECK(cb::evaluation_route(&p.sources, p.lane).revision == route.revision);
    auto next = p.control->submit(p.group.pad);
    REQUIRE(next);
    CHECK(next->command.evaluation_id == id('b'));
    p.inv.evaluation_id = next->command.evaluation_id;
    p.issue();
    CHECK(p.control->submitted() == 1);
    CHECK_FALSE(p.control->submit(p.group.pad));
}

TEST_CASE("Live Stroke Evidence advances a full history ring only on acceptance") {
    using Signal = RoutedPen::Signal;
    RoutedPen p;
    for (auto& source : p.bp.sources)
        if (!source.evaluation_catalog.empty()) source.history = 1;
    p.history.configure(p.bp);
    std::optional<History> saved(std::in_place, p.group, p.history);
    const auto first = full(id('b'), 0, 1, {}, false, 6);
    auto accepted = match(read_full(first), first);
    REQUIRE(accepted);
    saved->publish(p.history.run(), *accepted);
    REQUIRE(saved->at(0));
    REQUIRE(p.history.retained_bytes() == first.nbytes());

    auto wire = p.issue();
    p.sink.evaluation({Signal::Pending, 9, p.name, 1, 4});
    p.sink.evaluation({Signal::Open, 9, p.name, 1, 4});
    auto next = full(id('a'), 1, 0, {}, false, 6);
    bool accept = false;
    SUBCASE("Clear revokes the request before a new step arrives") {
        p.edit('c', 0, "clear", 0);
        p.control->accept_input(false);
        CHECK_FALSE(wire->active());
    }
    SUBCASE("A late result arrives after refusal while the live selection remains") {
        wire->finish(false, "Refused");
        *p.receipt = false;
        p.poll();
        wire.reset();
    }
    SUBCASE("A delayed reply arrives after the controller closes") {
        p.control.reset();
        saved.reset();
        wire.reset();
    }
    SUBCASE("A foreign publication arrives during a live request") {
        next = full(id('c'), 1, 0, {}, false, 6);
    }
    SUBCASE("The matching packet lacks the occlusion role") {
        next = full('a', 1);
    }
    SUBCASE("The matching table has invalid probabilities") {
        next = full(id('a'), 1, 0, {}, false, 6, true);
    }
    SUBCASE("A valid reply stays private through preparation and commits during scrub") {
        accept = true;
    }

    caliper_live::Snapshot snap;
    snap.host_base = next.mutable_data();
    snap.kind = CALIPER_LIVE_KIND_HEATMAP;
    snap.dtype = CALIPER_DT_F32;
    snap.ndim = 2;
    snap.shape[0] = 1;
    snap.shape[1] = static_cast<std::int64_t>(next.numel());
    snap.copied_bytes = next.nbytes();
    snap.step = 1;
    const auto data = caliper_net::wire::Section::make("data", CALIPER_NET_DTYPE_F32, next.shape(),
                                                       next.data(), next.nbytes());
    REQUIRE(p.sink.evaluation({Signal::Packet, 9, p.name, 1, 4, false, 1, &data, &snap}));
    History reopened(p.group, p.history);
    REQUIRE(reopened.at(0));
    CHECK(p.history.retained_bytes() == first.nbytes());

    // The full alias and the later catalog poll must not bypass the watch.
    const std::string alias = "eval.owned." + p.lane;
    p.catalog->retain_snapshot(alias, snap);
    caliper_host::LiveCatalog::ViewFrame frame;
    frame.name = p.name;
    frame.kind = snap.kind;
    frame.has_payload = true;
    frame.shape = next.shape();
    frame.data = next.data();
    frame.payload_bytes = next.nbytes();
    frame.step = snap.step;
    frame.updates = 1;
    p.catalog->apply(true, "session", {frame});
    if (wire) {
        wire->finish(true, {});
        *p.receipt = true;
    }
    if (p.control) p.poll();
    reopened.refresh(p.group);
    REQUIRE(reopened.at(1));
    CHECK(reopened.at(1)->full->id == id('b'));
    REQUIRE(p.history.evaluation_at(p.group.full.catalog, 1));
    CHECK(p.history.evaluation_at(p.group.full.catalog, 1)->step == 0);
    CHECK(p.history.retained_bytes() == first.nbytes());
    if (accept) {
        REQUIRE(p.control->current != p.control->wanted);
        p.scrub(0);
        CHECK_FALSE(reopened.at(0));
        REQUIRE(reopened.at(1));
        CHECK(reopened.at(1)->full->id == id('a'));
        CHECK(p.history.retained_bytes() == next.nbytes());
        CHECK(p.history.retained_bytes() <= p.history.budget_bytes());

        // An independent viewer has no local claim and rebuilds from raw data.
        cb::StepHistory raw;
        raw.configure(p.bp);
        caliper_host::LiveCatalog::Options options;
        options.history = &raw;
        caliper_host::LiveCatalog viewer(options);
        viewer.apply(true, "session", {frame});
        History baseline(p.group, raw);
        baseline.refresh(p.group);
        REQUIRE(baseline.at(1));
        CHECK(baseline.at(1)->full->id == id('a'));
    }
}

}  // namespace
