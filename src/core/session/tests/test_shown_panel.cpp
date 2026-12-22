// Tests of the form of a panel in a frame (shown_panel.h): advance_panel() gives loading until the
// sources are complete, then the whole data at once, keeps the shown data while newer data waits,
// treats an unavailable source as an answer, and keeps the last complete data under a reference out
// of range. Each form comes back equal from its JSON.
#include "protocol/caliper_codes.gen.h"
#include <core/session/shown_panel.h>

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

using namespace caliper_builder;
using nlohmann::json;

namespace {

using State = caliper::SourceState;

std::shared_ptr<const PanelData> resolve_of(std::vector<State> states, Error error = {}, std::uint64_t generation = 1) {
    auto d = std::make_shared<PanelData>();
    d->panel = "map";
    d->primitive = blueprint::Primitive::heatmap;
    d->generation = generation;
    d->error = std::move(error);
    for (std::size_t i = 0; i < states.size(); ++i) {
        caliper::BoundSource b;
        b.source = "s" + std::to_string(i);
        b.slot = "values";
        b.state = states[i];
        d->sources.push_back(std::move(b));
    }
    return d;
}

Error busy() { return Error(caliper_codes::kResolveBusy, "The loader is at work."); }
Error out_of_range() { return Error(caliper_codes::kResolveOutOfRange, "The index is out of range.", "panel.bind.values"); }

}  // namespace

TEST_CASE("a panel is loading until every source is ready, then settled with the whole data") {
    PanelTrack t;
    const auto partial = resolve_of({State::ready, State::pending});
    CHECK(advance_panel(t, partial, {}));
    REQUIRE(t.shown);
    CHECK(t.shown->phase() == ShownPanel::Phase::loading);
    CHECK(t.shown->panel() == "map");
    CHECK_FALSE(t.shown->data());
    REQUIRE(t.shown->wait());
    CHECK(t.shown->wait()->sources.size() == 2);
    CHECK_FALSE(t.shown->wait()->loader_busy);

    const auto full = resolve_of({State::ready, State::ready});
    CHECK(advance_panel(t, full, {}));
    CHECK(t.shown->phase() == ShownPanel::Phase::settled);
    CHECK(t.shown->data() == full);
    CHECK_FALSE(t.shown->wait());
    CHECK(t.last_good == full);
}

TEST_CASE("the same resolve changes nothing, and the shown panel keeps its address") {
    PanelTrack t;
    const auto full = resolve_of({State::ready});
    CHECK(advance_panel(t, full, {}));
    const auto before = t.shown;
    CHECK_FALSE(advance_panel(t, full, {}));
    CHECK(t.shown == before);
    PanelOptionValues options;
    options.colormap = "magma";
    CHECK(advance_panel(t, full, options));
    CHECK(t.shown != before);
    CHECK(t.shown->options().colormap == std::optional<std::string>("magma"));
}

TEST_CASE("a settled panel holds its data while newer data waits") {
    PanelTrack t;
    const auto first = resolve_of({State::ready, State::ready});
    advance_panel(t, first, {});
    SUBCASE("sources that are not complete") {
        const auto partial = resolve_of({State::ready, State::pending}, {}, 2);
        CHECK(advance_panel(t, partial, {}));
        CHECK(t.shown->phase() == ShownPanel::Phase::held);
        CHECK(t.shown->data() == first);
        REQUIRE(t.shown->wait());
        CHECK(t.shown->wait()->sources[1].state == State::pending);
        const auto second = resolve_of({State::ready, State::ready}, {}, 3);
        CHECK(advance_panel(t, second, {}));
        CHECK(t.shown->phase() == ShownPanel::Phase::settled);
        CHECK(t.shown->data() == second);
    }
    SUBCASE("a busy loader") {
        CHECK(advance_panel(t, resolve_of({}, busy(), 2), {}));
        CHECK(t.shown->phase() == ShownPanel::Phase::held);
        CHECK(t.shown->data() == first);
        CHECK(t.shown->wait()->loader_busy);
    }
}

TEST_CASE("a busy loader without a shown frame is loading") {
    PanelTrack t;
    CHECK(advance_panel(t, resolve_of({}, busy()), {}));
    CHECK(t.shown->phase() == ShownPanel::Phase::loading);
    CHECK(t.shown->wait()->loader_busy);
}

TEST_CASE("an unavailable source is an answer") {
    PanelTrack t;
    const auto first = resolve_of({State::ready});
    advance_panel(t, first, {});
    const auto gone = resolve_of({State::unavailable},
                                 Error(caliper_codes::kResolveUnavailable, "The source s0 is unavailable.", "s0"), 2);
    CHECK(advance_panel(t, gone, {}));
    CHECK(t.shown->phase() == ShownPanel::Phase::settled);
    CHECK(t.shown->data() == gone);
    CHECK(t.last_good == first);
}

TEST_CASE("an error is settled as an explicit state and does not become the last complete data") {
    PanelTrack t;
    const auto bad = resolve_of({State::ready}, Error("resolve.shape", "The tensor has the wrong shape."));
    CHECK(advance_panel(t, bad, {}));
    CHECK(t.shown->phase() == ShownPanel::Phase::settled);
    CHECK(t.shown->data() == bad);
    CHECK_FALSE(t.last_good);
    // Without complete data before it, the next wait is a loading bar.
    CHECK(advance_panel(t, resolve_of({State::pending}, {}, 2), {}));
    CHECK(t.shown->phase() == ShownPanel::Phase::loading);
}

TEST_CASE("a reference out of range keeps the last complete data with a notice") {
    PanelTrack t;
    const auto first = resolve_of({State::ready});
    advance_panel(t, first, {});
    CHECK(advance_panel(t, resolve_of({State::ready}, out_of_range(), 7), {}));
    CHECK(t.shown->phase() == ShownPanel::Phase::settled);
    REQUIRE(t.shown->data());
    CHECK_FALSE(t.shown->data()->error);
    CHECK(t.shown->data()->generation == 7);
    CHECK(t.shown->notice().code == caliper_codes::kResolveOutOfRange);
    CHECK(t.last_good == t.shown->data());
}

TEST_CASE("an entity out of range keeps its last data") {
    PanelTrack t;
    auto first = std::make_shared<PanelData>();
    first->panel = "map";
    first->entities.resize(2);
    first->entities[0].path = "a";
    first->entities[0].generation = 1;
    first->entities[1].path = "b";
    advance_panel(t, first, {});
    auto next = std::make_shared<PanelData>(*first);
    next->generation = 2;
    next->entities[0].error = out_of_range();
    next->entities[0].generation = 2;
    CHECK(advance_panel(t, next, {}));
    REQUIRE(t.shown->data());
    CHECK_FALSE(t.shown->data()->entities[0].error);
    CHECK(t.shown->data()->entities[0].generation == 1);
    CHECK(t.shown->notice().code == caliper_codes::kResolveOutOfRange);
}

TEST_CASE("each form of a shown panel reads back from its JSON") {
    const auto data = resolve_of({State::ready, State::pending});
    const std::vector<std::shared_ptr<const PanelData>> panels = {data};
    PanelOptionValues options;
    options.colormap = "rdbu";
    options.range = std::array<double, 2>{-1.0, 1.0};
    const auto round = [&](const ShownPanel& in) {
        ShownPanel out;
        std::string why;
        REQUIRE_MESSAGE(shown_panel_from_json(shown_panel_json(in, panels), panels, &out, &why), why);
        CHECK(out.phase() == in.phase());
        CHECK(out.panel() == in.panel());
        CHECK(out.data() == in.data());
        CHECK(out.options() == in.options());
        CHECK(out.notice().code == in.notice().code);
        CHECK((out.wait() != nullptr) == (in.wait() != nullptr));
        if (out.wait() && in.wait()) CHECK(*out.wait() == *in.wait());
    };
    round(ShownPanel::loading("map", PanelWait{data->sources, false}));
    round(ShownPanel::settled(data, options, out_of_range()));
    round(ShownPanel::held(data, options, {}, PanelWait{data->sources, true}));

    SUBCASE("data that the frame does not hold travels with the shown panel") {
        const ShownPanel held = ShownPanel::held(resolve_of({State::ready}, {}, 9), options, {}, PanelWait{});
        const json form = shown_panel_json(held, panels);
        CHECK(form.contains("own"));
        ShownPanel out;
        std::string why;
        REQUIRE_MESSAGE(shown_panel_from_json(form, panels, &out, &why), why);
        REQUIRE(out.data());
        CHECK(out.data()->generation == 9);
    }
    SUBCASE("a field that does not decode is named") {
        ShownPanel out;
        std::string why;
        CHECK_FALSE(shown_panel_from_json(json{{"panel", "map"}, {"phase", "gone"}}, panels, &out, &why));
        CHECK(why == "shown.phase: not loading, settled or held");
        CHECK_FALSE(shown_panel_from_json(json{{"panel", "map"}, {"phase", "settled"}, {"data", 4}}, panels, &out, &why));
        CHECK(why == "shown.data: not the index of a panel");
    }
}

TEST_CASE("a settled or held panel without data is loading") {
    CHECK(ShownPanel::settled(nullptr, {}).phase() == ShownPanel::Phase::loading);
    CHECK(ShownPanel::held(nullptr, {}, {}, {}).phase() == ShownPanel::Phase::loading);
}
