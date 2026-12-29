// The bindings of the Stroke Evidence instrument and its accepted results: which publication each version of the pieces
// reads, which results belong together, and how many steps the history keeps.
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/interface_engine/luau_checks.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"
#include "runtime/blueprint_runtime/tests/exemplar_test_support.h"
#include "runtime/blueprint_runtime/tests/stroke_test_data.h"

#include <core/session/evaluation_frame.h>
#include <core/session/history.h>
#include <core/session/page_snapshot.h>
#include <core/session/resolve.h>
#include <core/session/session.h>

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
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

TEST_CASE("Stroke Evidence requires the versioned group and all its activation bindings") {
    auto bp = instrument();
    REQUIRE(Bindings::from(bp));
    std::reverse(bp.programs.begin(), bp.programs.end());
    bp.instrument.title = "Copy";
    REQUIRE(Bindings::from(bp));
    auto duplicate = bp;
    duplicate.programs.push_back(bp.programs.front());
    CHECK_FALSE(Bindings::from(duplicate));
    auto prior = bp;
    --prior.programs.front().piece->version;
    CHECK_FALSE(Bindings::from(prior));
    for (auto& p : bp.panels) p.bind.erase("eval_conv1");
    CHECK_FALSE(Bindings::from(bp));
    CHECK_FALSE(read_full(full('a', 0, true)));
    CHECK_FALSE(match(read_full(full('a', 0)), scores('e', 'a', 1, true)));
}

TEST_CASE("Stroke Evidence finds the bindings of each version that a saved workspace can pin") {
    // A saved workspace keeps its pins, thus a version stays in this list when the example takes the next one.
    const std::map<std::string, std::vector<std::uint32_t>> versions{
        {"digit_draw_pad", {6, 7, 8, 9, 10}}, {"stroke_evidence", {3, 4, 5, 6}}, {"conv_layer_maps", {4, 5}},
        {"pool_and_channel_detail", {4, 5, 6}}, {"dense_layer_response", {4, 5, 6}}};
    const auto example = instrument(true);
    REQUIRE(example.programs.size() == versions.size());
    for (std::size_t i = 0; i < example.programs.size(); ++i) {
        const auto& piece = *example.programs[i].piece;
        CAPTURE(piece.name);
        const auto& accepted = versions.at(piece.name);
        CHECK(accepted.back() == piece.version);
        for (const auto version : accepted) {
            CAPTURE(version);
            auto saved = example;
            saved.programs[i].piece->version = version;
            const auto bindings = Bindings::from(saved);
            REQUIRE(bindings);
            CHECK(bindings->combined);
        }
        for (const auto version : {accepted.front() - 1, accepted.back() + 1}) {
            auto unknown = example;
            unknown.programs[i].piece->version = version;
            CHECK_FALSE(Bindings::from(unknown));
        }
    }
}

TEST_CASE("Live Stroke Evidence selects one complete publication or an older legacy pair") {
    auto bp = instrument(true);
    const auto group = Bindings::from(bp).value();
    REQUIRE(group.combined);
    CHECK_FALSE(Bindings::from(instrument())->combined);
    // A saved workspace can still pin the pad before its last text change.
    auto saved_pin = bp;
    --saved_pin.programs.front().piece->version;
    REQUIRE(Bindings::from(saved_pin));
    CHECK(Bindings::from(saved_pin)->combined);
    auto mixed = bp;
    const auto evidence_version = std::exchange(mixed.programs.back().piece->version, 2);
    CHECK_FALSE(Bindings::from(mixed));
    for (auto& panel : mixed.panels) panel.bind.erase("eval_reply_legacy");
    mixed.programs.back().piece->version = evidence_version;
    CHECK_FALSE(Bindings::from(mixed));
    cb::StepHistory raw;
    raw.configure(bp);
    History saved(group, raw);
    auto first = full(id('a'), 0, 0, {}, false, 1);
    auto middle = full(id('b'), 12, 1, {}, false, 3);
    auto last = full(id('c'), 14, 2, {}, false, 5);
    auto bad = full(id('d'), 14, 3, {}, false, 6, true);
    CHECK_FALSE(match(read_full(bad), bad));
    CHECK_FALSE(match(read_full(first), middle));
    raw.append_view(group.full.catalog, 0, first);
    raw.append_view(group.full.catalog, 10, full('e', 10));
    raw.append_view(group.full.catalog, 12, middle);
    raw.append_view(group.scores.catalog, 14, scores('f', 'e', 14));
    saved.refresh(group);
    REQUIRE(saved.at(0));
    CHECK(saved.at(0)->square == 1);
    REQUIRE(saved.at(13));
    CHECK(saved.at(13)->scores.id == id('b'));
    CHECK(saved.at(13)->scores.parent_id.empty());
    REQUIRE(saved.at(14));
    CHECK(saved.at(14)->scores.id == id('f'));
    REQUIRE(saved.claim(raw.run()));
    raw.append_view(group.full.catalog, 14, last);
    CHECK(saved.at(14)->scores.id == id('f'));
    auto valid = match(read_full(last), last);
    REQUIRE(valid);
    auto sample = std::make_shared<cb::EvaluationFrame>();
    sample->epoch = raw.epoch();
    auto page = std::make_shared<cb::PageFrame>();
    page->run = raw.run();
    sample->page = page;
    for (const auto& name : {group.full.catalog, group.scores.catalog})
        sample->lanes[name].history = cb::AcceptedEvaluations::snapshot(raw, name);
    std::vector<cb::EvaluationChange> updates;
    History held(group, [&](cb::EvaluationChange edit) { updates.push_back(std::move(edit)); });
    held.bind(sample);
    held.publish(raw.run(), *valid);
    REQUIRE(updates.size() == 1);
    CHECK(saved.at(14)->scores.id == id('f'));
    updates.front().apply(raw);
    CHECK(saved.at(14)->scores.id == id('c'));
    REQUIRE(held.at(14));
    CHECK(held.at(14)->scores.id == id('f'));
    auto bytes = raw.retained_bytes();
    raw.append_view(group.full.catalog, 14, bad);
    History reopened(group, raw);
    reopened.refresh(group);
    REQUIRE(reopened.at(14));
    CHECK(reopened.at(14)->square == 5);
    CHECK(raw.retained_bytes() == bytes + bad.nbytes());
    for (auto& source : bp.sources) {
        if (source.id == "eval_reply_legacy") source.history = 1;
        if (source.id == "eval_reply") source.history = 2;
    }
    raw.configure(bp);
    raw.append_view(group.scores.catalog, 15, scores('a', 'f', 15));
    CHECK_FALSE(reopened.at(11));
    REQUIRE(reopened.at(12));
    CHECK(reopened.at(12)->square == 3);
    CHECK(reopened.at(15)->square == 5);
}

TEST_CASE("Live Stroke Evidence keeps one result for each step of the stock run") {
    const auto demo = exemplar_test::read_text_file(CALIPER_EXAMPLES_DIR "/mnist/demo.toml");
    const std::string argument = "\"--steps\", \"";
    const auto at = demo.find(argument);
    REQUIRE(at != std::string::npos);
    const int steps = std::stoi(demo.substr(at + argument.size()));
    int evaluations = 0;
    for (const auto& source : instrument(true).sources) {
        if (source.evaluation_catalog.empty()) continue;
        CHECK_MESSAGE(source.history == steps, source.id);
        ++evaluations;
    }
    CHECK(evaluations == 11);
}

TEST_CASE("Live Stroke Evidence applies the occlusion depth only to combined frames") {
    auto bp = instrument(true);
    for (auto& source : bp.sources)
        if (source.id == "eval_reply") source.history = 1;
    const auto group = Bindings::from(bp).value();
    cb::StepHistory raw;
    raw.configure(bp);
    raw.append_view(group.full.catalog, 2, full('a', 2));
    raw.append_view(group.scores.catalog, 3, scores('b', 'a', 3));
    raw.append_view(group.full.catalog, 4, full(id('c'), 4, 2, {}, false, 5));
    History saved(group, raw);
    saved.refresh(group);
    REQUIRE(saved.at(3));
    CHECK(saved.at(3)->full->id == id('a'));
    REQUIRE(saved.at(4));
    CHECK(saved.at(4)->full->id == id('c'));
    SUBCASE("Raw publications") {}
    SUBCASE("After the first claim") { REQUIRE(saved.claim(raw.run())); }
    raw.append_view(group.full.catalog, 5, full(id('d'), 5, 3, {}, false, 6));
    saved.refresh(group);
    REQUIRE(saved.at(4));
    CHECK(saved.at(4)->full->id == id('a'));
    CHECK(saved.at(4)->scores.id == id('b'));
}

TEST_CASE("Stroke Evidence uses both original steps and both retained depths") {
    auto bp = instrument();
    auto bindings = Bindings::from(bp);
    REQUIRE(bindings);
    cb::StepHistory raw;
    raw.configure(bp);
    raw.append_view(bindings->full.catalog, 700, full('a', 0));
    raw.append_view(bindings->scores.catalog, 700, scores('c', 'a', 4));
    raw.append_view(bindings->full.catalog, 700, full('b', 10));
    raw.append_view(bindings->scores.catalog, 700, scores('d', 'a', 11));
    raw.append_view(bindings->scores.catalog, 700, scores('e', 'b', 14));
    raw.append_view(bindings->scores.catalog, 700, scores('f', 'c', 18));
    History kept(*bindings, raw);
    kept.refresh(*bindings);
    CHECK_FALSE(kept.at(3));
    REQUIRE(kept.at(4));
    CHECK(kept.at(4)->full->step == 0);
    CHECK(kept.at(10)->scores.id == id('c'));
    CHECK(kept.at(13)->scores.id == id('d'));
    CHECK(kept.at(14)->full->id == id('b'));
    CHECK(kept.at(18)->position() == 14);
    bindings->full.depth = 1;
    kept.refresh(*bindings);
    CHECK_FALSE(kept.at(13));
    bindings->scores.depth = 1;
    kept.refresh(*bindings);
    CHECK_FALSE(kept.at(18));
}

TEST_CASE("Stroke Evidence pins A for delayed scores after B replaces the full frame") {
    auto bp = instrument();
    const auto bindings = Bindings::from(bp);
    REQUIRE(bindings);
    cb::StepHistory raw;
    raw.configure(bp);
    History kept(*bindings, raw);
    auto a = full('a', 10);
    auto b = full('b', 10);
    auto c = scores('c', 'a', 10);
    raw.append_view(bindings->full.catalog, 10, a);
    auto pinned = read_full(a);
    raw.append_view(bindings->full.catalog, 10, b);
    raw.append_view(bindings->scores.catalog, 10, c);
    kept.refresh(*bindings);
    CHECK_FALSE(kept.at(10));
    auto pair = match(pinned, c);
    REQUIRE(pair);
    kept.accept(pair);
    REQUIRE(kept.at(10));
    for (const auto& [name, tensor] : pinned->slots) {
        const auto selected = kept.at(10);
        const auto& actual = selected->full->slots.at(name);
        REQUIRE(actual.shape() == tensor.shape());
        REQUIRE(actual.nbytes() == tensor.nbytes());
        CHECK(std::memcmp(actual.data(), tensor.data(), tensor.nbytes()) == 0);
    }
    raw.append_view(bindings->scores.catalog, 10, scores('d', 'b', 10, true));
    kept.refresh(*bindings);
    CHECK(kept.at(10)->scores.id == id('c'));
    cb::DataSources sources;
    {
        cb::DataSources::Frame display(sources);
        kept.refresh(*bindings, &sources);
        raw.append_view(bindings->scores.catalog, 10, scores('e', 'b', 10));
        kept.refresh(*bindings, &sources);
        CHECK(kept.at(10)->scores.id == id('c'));
    }
    kept.refresh(*bindings, &sources);
    CHECK(kept.at(10)->scores.id == id('e'));
    CHECK(kept.at(10)->full->slots.at("eval_conv1").element(0) == 1);
}

TEST_CASE("Stroke Evidence resolves original and refreshed held pairs from accepted frames") {
    const auto bp = instrument();
    const auto group = Bindings::from(bp).value();
    auto opened = cb::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("stroke-held-pairs"));
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    auto& session = *opened.session;
    auto& raw = session.history();
    raw.configure(bp);
    auto live = std::make_shared<exemplar_test::SyntheticMnistLiveSource>();
    auto& sources = session.data_sources();
    REQUIRE(sources.set(cb::CatalogKind::live, live));
    auto publish = [&](const std::string& catalog, const cb::TensorData& frame) {
        raw.append_view(catalog, 100, frame);
        live->set_tensor(catalog, frame);
    };
    publish(group.full.catalog, full('a', 10));
    publish(group.scores.catalog, scores(id('c'), id('a'), 11, 6, -1));
    publish(group.scores.catalog, scores(id('d'), id('a'), 14, 6, -2));
    publish(group.full.catalog, full('b', 20));
    publish(group.scores.catalog, scores(id('e'), id('b'), 21, 6, -3));
    publish(group.scores.catalog, scores(id('f'), id('b'), 24, 6, -4));
    History saved(group, raw);
    saved.refresh(group);
    const auto bytes = raw.retained_bytes();
    REQUIRE(saved.claim(raw.run()));
    CHECK(raw.retained_bytes() == bytes);
    const auto other = full('c', 10);
    const auto duplicate = scores('a', 'b', 24);
    publish(group.full.catalog, other);
    publish(group.scores.catalog, duplicate);
    CHECK(raw.retained_bytes() == bytes + other.nbytes() + duplicate.nbytes());

    cb::ChainContext ctx{nullptr, &raw, 10, false};
    auto read = [&] {
        auto data = cb::resolve_panel(bp, group.evidence, session.store(), {}, &sources, &ctx);
        REQUIRE_MESSAGE(data.error.ok(), data.error.message);
        CHECK(data.generation == cb::panel_generation(bp, group.evidence, sources, &ctx));
        return data;
    };
    CHECK(read().slots.empty());
    auto check = [&](int step, char parent, int first, char child, int last, float cell) {
        ctx.cursor_step = step;
        const auto data = read();
        REQUIRE(data.slots.size() == 2);
        const auto& reply = data.slots.front();
        const auto& row = data.slots.back();
        CHECK(row.evaluation_id == id(parent));
        CHECK(row.snapshot_step == first);
        CHECK(row.tensor.element(1) == parent - 'a');
        CHECK(reply.evaluation_id == id(child));
        CHECK(reply.parent_evaluation == row.evaluation_id);
        CHECK(reply.snapshot_step == last);
        CHECK(reply.tensor.element(14) == cell);
        const auto pair = saved.at(step);
        REQUIRE(pair);
        CHECK(pair->full->id == row.evaluation_id);
        CHECK(pair->scores.id == reply.evaluation_id);
        CHECK(pair->full->slots.at("eval_conv1").element(0) == parent - 'a');
        CHECK(pair->scores.tensor.element(14) == cell);
    };
    check(11, 'a', 10, 'c', 11, -1);
    check(20, 'a', 10, 'd', 14, -2);
    check(21, 'b', 20, 'e', 21, -3);
    check(24, 'b', 20, 'f', 24, -4);
    ctx.cursor_live = true;
    const auto current = read();
    REQUIRE(current.slots.size() == 2);
    CHECK(current.slots.front().evaluation_id == id('a'));
    const auto snapshot = raw.clone();
    ctx.cursor_live = false;
    check(24, 'b', 20, 'f', 24, -4);
    raw.forget_view(group.scores.catalog);
    CHECK_FALSE(saved.at(21));
    const auto copy = History(group, *snapshot).at(21);
    REQUIRE(copy);
    CHECK(copy->scores.id == id('e'));
    publish(group.scores.catalog, duplicate);
    CHECK(read().slots.empty());
}

TEST_CASE("Live Stroke Evidence resolves the accepted publication across every panel") {
    const auto bp = instrument(true);
    const auto group = Bindings::from(bp).value();
    auto opened = cb::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("stroke-live-selection"));
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    auto& session = *opened.session;
    auto& raw = session.history();
    raw.configure(bp);
    auto live = std::make_shared<exemplar_test::SyntheticMnistLiveSource>();
    auto& sources = session.data_sources();
    REQUIRE(sources.set(cb::CatalogKind::live, live));
    History saved(group, raw);
    REQUIRE(saved.claim(raw.run()));
    auto a = full(id('a'), 0, 0, {}, false, 6);
    auto b = full(id('b'), 0, 1, {}, false, 3);
    raw.append_view(group.full.catalog, 0, a);
    live->set_tensor(group.full.catalog, a);
    cb::ChainContext ctx{nullptr, &raw, 0, true};
    auto verify = [&](const Selection& expected) {
        for (const auto& panel : group.programs) {
            const auto data = cb::resolve_panel(bp, panel.first, session.store(), {}, &sources, &ctx);
            REQUIRE_MESSAGE(data.error.ok(), data.error.message);
            CHECK(data.generation == cb::panel_generation(bp, panel.first, sources, &ctx));
            std::set<std::string> seen;
            for (const auto& slot : data.slots) {
                if (slot.slot == "conv1_filters") continue;
                REQUIRE(expected);
                REQUIRE(slot.slot != "eval_reply_legacy");
                seen.insert(slot.slot);
                CHECK(slot.evaluation_id == expected->full->id);
                CHECK(slot.parent_evaluation.empty());
                if (expected->full->step < 0) CHECK_FALSE(slot.snapshot_step);
                else CHECK(slot.snapshot_step == expected->full->step);
                const auto& original = slot.slot == "eval_reply" ? expected->scores.tensor :
                                       expected->full->slots.at(slot.slot);
                REQUIRE(slot.tensor.shape() == original.shape());
                REQUIRE(slot.tensor.nbytes() == original.nbytes());
                CHECK(std::memcmp(slot.tensor.data(), original.data(), original.nbytes()) == 0);
            }
            if (expected) {
                CHECK(seen.count("eval_result"));
                if (panel.first == group.evidence) CHECK(seen.count("eval_reply"));
                for (const auto& binding : bp.find_panel(panel.first)->bind)
                    if (binding.first != "conv1_filters" && binding.first != "eval_reply_legacy")
                        CHECK(seen.count(binding.first));
            }
        }
    };
    verify({});
    auto first = match(read_full(a), a);
    REQUIRE(first);
    saved.publish(raw.run(), *first);
    raw.append_view(group.full.catalog, 0, b);
    live->set_tensor(group.full.catalog, b);
    verify(first);
    ctx.cursor_live = false;
    verify(first);
    auto unstamped = full(id('c'), -1, 2, {}, false, 5);
    auto current = match(read_full(unstamped, true), unstamped);
    REQUIRE(current);
    saved.publish(raw.run(), *current, false);
    verify(first);
    ctx.cursor_live = true;
    verify(current);
    REQUIRE(saved.claim(raw.run()));
    verify({});
    ctx.cursor_live = false;
    verify(first);
}

TEST_CASE("Stroke Evidence releases displaced bytes when the pair exceeds the history budget") {
    auto bp = instrument();
    for (auto& source : bp.sources)
        if (!source.evaluation_catalog.empty()) source.history = 1;
    const auto group = Bindings::from(bp).value();
    const auto a = full('a', 10);
    const auto c = scores('c', 'a', 14);
    cb::StepHistory raw(a.nbytes() + c.nbytes());
    raw.configure(bp);
    raw.append_view(group.full.catalog, 10, a);
    raw.append_view(group.scores.catalog, 14, c);
    History saved(group, raw);
    saved.refresh(group);
    REQUIRE(saved.claim(raw.run()));
    REQUIRE(saved.at(14));
    raw.append_view(group.full.catalog, 10, full('b', 10));
    CHECK(raw.retained_bytes() <= raw.budget_bytes());
    CHECK_FALSE(saved.at(14));
    raw.append_view(group.full.catalog, 10, a);
    REQUIRE(raw.evaluation_at(group.full.catalog, 10));
    CHECK(raw.retained_bytes() == raw.budget_bytes());
    saved.refresh(group);
    CHECK_FALSE(saved.at(14));
}

}  // namespace
