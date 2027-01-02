// The session tests of the kept steps (design/instrument-interface.md, Step
// History): the depth, the history point, one value per step, the budget,
// the reset, and the cursor's moves over the kept steps.
#include <doctest/doctest.h>

#include <core/session/history.h>
#include <core/session/resolve.h>
#include <core/session/values.h>
#include <core/blueprint/format.h>

#include "core/session/tests/helpers.h"
#include "protocol/env_gen.h"

#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "support/scoped_env.h"

using namespace caliper_builder;

namespace {

using caliper_test::ScopedEnv;

blueprint::Blueprint parse(const std::string& toml) {
    blueprint::ParseResult r = blueprint::parse_toml(toml);
    INFO(toml);
    REQUIRE(r.ok());
    return r.blueprint;
}

// A f32 tensor of `shape`, every element `fill`; a fresh buffer each call.
TensorData filled(std::vector<std::int64_t> shape, float fill) {
    TensorResult r = TensorData::allocate(DType::f32, shape);
    REQUIRE(r.error.ok());
    auto* p = reinterpret_cast<float*>(r.tensor.mutable_data());
    for (std::uint64_t i = 0; i < r.tensor.numel(); ++i) p[i] = fill;
    return r.tensor;
}

const char* kHead = "caliper_blueprint = 4\n";

}  // namespace

TEST_CASE("a live tensor source keeps 64 steps by default and its history when given") {
    const blueprint::Blueprint s = parse(std::string(kHead) +
                               "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n"
                               "[[source]]\nid = \"deep\"\ncatalog = \"live:act\"\nhistory = 100\n"
                               "[[source]]\nid = \"none\"\ncatalog = \"live:act\"\nhistory = 0\n"
                               "[[source]]\nid = \"derived\"\nfrom = \"act\"\n"
                               "[[source]]\nid = \"file\"\ncatalog = \"tensor:w\"\n");
    CHECK(history_depth(s, *s.find_source("act")) == kDefaultLiveDepth);
    CHECK(history_depth(s, *s.find_source("deep")) == 100);
    CHECK(history_depth(s, *s.find_source("none")) == 0);
    CHECK(history_depth(s, *s.find_source("derived")) == 0);
    CHECK(history_depth(s, *s.find_source("file")) == 0);

    StepHistory h;
    h.configure(s);
    for (int step = 1; step <= 150; ++step) h.append("live:act", step, filled({4}, float(step)));
    std::map<std::string, KeptSource> kept;
    for (const KeptSource& k : h.kept()) kept[k.id] = k;
    REQUIRE(kept.size() == 2);
    CHECK(kept["act"].steps == 64);
    CHECK(kept["act"].first == 87);
    CHECK(kept["act"].last == 150);
    CHECK(kept["act"].requested == 64);
    CHECK(kept["act"].bytes == 64 * 16);
    CHECK(kept["deep"].steps == 100);
    CHECK(kept["deep"].first == 51);
    const std::vector<std::string> ids = kept_catalog_ids(h);
    CHECK(ids == std::vector<std::string>{"live:act"});
}

TEST_CASE("the kept value is the value after the longest reference-free run of shipped steps") {
    const blueprint::Blueprint s = parse(std::string(kHead) +
                               "[[state]]\nid = \"token\"\ntype = \"integer\"\n"
                               "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n"
                               "transform = [{ op = \"reduce\", fn = \"sum\", axis = 1 },"
                               " { op = \"slice\", axis = 0, index = { state = \"token\" } }]\n");
    const blueprint::Source& act = *s.find_source("act");
    CHECK(history_point(s, act) == 1);
    StepHistory h;
    h.configure(s);
    h.append("live:act", 7, filled({3, 2}, 1.5f));
    const auto v = h.at("act", 7);
    REQUIRE(v);
    CHECK(v->first == 7);
    CHECK(v->second.shape() == std::vector<std::int64_t>{3});
    CHECK(v->second.element(0) == doctest::Approx(3.0));
}

TEST_CASE("one value per step, the newest at or before a step, and a window by step numbers") {
    const blueprint::Blueprint s = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n");
    StepHistory h;
    h.configure(s);
    h.append("live:other", 3, filled({1}, 9));   // not a root of the blueprint: nothing kept
    CHECK(h.kept_steps().empty());
    for (int step : {10, 20, 30}) h.append("live:act", step, filled({1}, float(step)));
    h.append("live:act", 30, filled({1}, 31));   // a later value of the newest step replaces it
    CHECK(h.kept_steps() == std::vector<std::int64_t>{10, 20, 30});
    CHECK(h.at("act", 25)->first == 20);
    CHECK(h.at("act", 25)->second.element(0) == doctest::Approx(20));
    CHECK(h.at("act", 35)->second.element(0) == doctest::Approx(31));
    CHECK_FALSE(h.at("act", 5));
    const auto w = h.window("act", 15, 30);
    REQUIRE(w.size() == 2);
    CHECK(w[0].first == 20);
    CHECK(w[1].first == 30);
    // A new shape keeps older point values but starts a new stacked window.
    h.append("live:act", 40, filled({2}, 1));
    CHECK(h.kept_steps() == std::vector<std::int64_t>{10, 20, 30, 40});
    CHECK(h.at("act", 30)->second.shape() == std::vector<std::int64_t>{1});
    CHECK(h.at("act", 30)->second.element(0) == 31);
    const auto reshaped = h.window("act", 15, 40);
    REQUIRE(reshaped.size() == 1);
    CHECK(reshaped.front().first == 40);
}

TEST_CASE("a change of a source's chain clears its steps, and an unrelated edit keeps them") {
    const std::string base = std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n";
    StepHistory h;
    h.configure(parse(base));
    h.append("live:act", 1, filled({2}, 1));
    h.configure(parse(base + "[[source]]\nid = \"other\"\ncatalog = \"live:b\"\n"));
    CHECK(h.kept_steps() == std::vector<std::int64_t>{1});
    h.configure(parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n"
                                           "transform = [{ op = \"reduce\", fn = \"mean\", axis = 0 }]\n"));
    CHECK(h.kept_steps().empty());
    h.append("live:act", 2, filled({2}, 1));
    h.clear();
    CHECK(h.kept_steps().empty());
    CHECK(h.cursor().live);
}

TEST_CASE("saved instruments keep their own source shapes at the same step") {
    const blueprint::Blueprint s = parse(std::string(kHead) +
                                         "[[source]]\nid = \"eval_result\"\ncatalog = \"live:eval.classification\"\nhistory = 64\n");
    StepHistory h;
    h.configure(s, "digit_occlusion");
    h.append_view("live:eval.classification", 3, filled({2, 2}, 1));
    h.configure(s, "spatial_robustness");
    h.append_view("live:eval.classification", 3, filled({3, 2}, 2));
    h.append_view("live:eval.classification", 400, filled({3, 2}, 3));

    h.configure(s, "digit_occlusion");
    auto kept = h.at("eval_result", 3);
    REQUIRE(kept);
    CHECK(kept->second.shape() == std::vector<std::int64_t>{2, 2});
    CHECK(kept->second.element(0) == 1);
    h.append_view("live:eval.classification", 400, filled({2, 2}, 4));
    CHECK(h.at("eval_result", 400)->second.element(0) == 4);

    h.configure(s, "spatial_robustness");
    kept = h.at("eval_result", 3);
    REQUIRE(kept);
    CHECK(kept->second.shape() == std::vector<std::int64_t>{3, 2});
    CHECK(kept->second.element(0) == 2);
    CHECK(h.at("eval_result", 400)->second.element(0) == 3);
}

TEST_CASE("a new instrument never inherits raw evaluations from another instrument") {
    const blueprint::Blueprint morph = parse(std::string(kHead) +
        "[[source]]\nid = \"eval_result\"\ncatalog = \"live:eval.classification\"\nhistory = 64\n");
    const blueprint::Blueprint draw = parse(std::string(kHead) +
        "[[source]]\nid = \"eval_result\"\ncatalog = \"live:eval.single.classification\"\nhistory = 64\n");
    StepHistory h;
    h.configure(morph, "morph");
    h.append_view("live:eval.single.classification", 400, filled({1, 2}, 7));
    h.configure(draw, "draw");
    CHECK_FALSE(h.at("eval_result", 400));
    REQUIRE(h.at("live:eval.single.classification", 400));

    h.append_view("live:eval.single.classification", 400, filled({1, 2}, 9));
    h.configure(morph, "morph");
    h.configure(draw, "draw");
    const auto kept = h.at("eval_result", 400);
    REQUIRE(kept);
    CHECK(kept->second.element(0) == 9);
}

TEST_CASE("saved instruments rebuild training sources from newer raw snapshots") {
    const blueprint::Blueprint s = parse(std::string(kHead) +
                                         "[[source]]\nid = \"accuracy_history\"\ncatalog = \"live:accuracy\"\nhistory = 64\n");
    StepHistory h;
    h.configure(s, "class_separation");
    h.append_view("live:accuracy", 10, filled({1}, 10));
    h.configure(s, "draw");
    h.append_view("live:accuracy", 20, filled({1}, 20));
    h.append_view("live:accuracy", 30, filled({1}, 30));
    h.configure(s, "class_separation");
    const auto values = h.window("accuracy_history", 0, 30);
    REQUIRE(values.size() == 3);
    CHECK(values.back().first == 30);
    CHECK(values.back().second.element(0) == 30);
}

TEST_CASE("each shown instrument reads its own sources, also when two of them use one source ID") {
    const auto a = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 2\n");
    const auto b = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:other\"\n");
    StepHistory h;
    InstrumentHistory first(h, "a"), second(h, "b");
    h.show({{"a", a, {}}, {"b", b, {}}});
    for (int step = 1; step <= 3; ++step) {
        h.append_view("live:act", step, filled({1}, float(step)));
        h.append_view("live:other", step, filled({2}, float(-step)));
    }
    CHECK(h.at("act", 3)->second.element(0) == 3);   // the instrument of the app window comes first
    CHECK(first.at("act", 3)->second.element(0) == 3);
    CHECK(second.at("act", 3)->second.element(0) == -3);
    CHECK(first.window("act", 1, 3).size() == 2);
    CHECK(second.window("act", 1, 3).size() == 3);
    CHECK(first.kept_steps() == std::vector<std::int64_t>{2, 3});
    CHECK(second.kept_steps() == std::vector<std::int64_t>{1, 2, 3});
    REQUIRE(second.kept().size() == 1);
    CHECK(second.kept()[0].steps == 3);
    CHECK(second.at("live:act", 1)->second.element(0) == 1);   // all instruments read the views of the run

    // The app window changes to b, and no window shows a. Then a returns with the steps of the raw view.
    h.show({{"b", b, {}}});
    CHECK(h.at("act", 3)->second.element(0) == -3);
    CHECK_FALSE(first.at("act", 3));
    h.append_view("live:act", 4, filled({1}, 4));
    h.show({{"b", b, {}}, {"a", a, {}}});
    CHECK(h.at("act", 4)->second.element(0) == -3);
    REQUIRE(first.window("act", 1, 4).size() == 2);
    CHECK(first.at("act", 4)->second.element(0) == 4);

    // A copy for one instrument has that instrument first.
    CHECK(second.copy()->at("act", 4)->second.element(0) == -3);
    CHECK(first.copy()->at("act", 4)->second.element(0) == 4);

    // The other run has its own steps for both instruments.
    h.select_run("second");
    CHECK_FALSE(first.at("act", 4));
    h.append_view("live:other", 7, filled({2}, -7));
    CHECK_FALSE(first.at("act", 7));
    CHECK(second.at("act", 7)->second.element(0) == -7);
}

TEST_CASE("the evaluations of an instrument stay while no window shows it, until it ends") {
    const auto s = parse(std::string(kHead) +
                         "[[source]]\nid = \"eval_result\"\ncatalog = \"live:eval.classification\"\nhistory = 64\n");
    const auto other = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n");
    StepHistory h;
    InstrumentHistory a(h, "a");
    h.select_run("first");
    h.show({{"b", other, {}}, {"a", s, {}}});
    h.append_view("live:eval.classification", 3, filled({1}, 1));
    h.show({{"b", other, {}}});
    CHECK_FALSE(a.at("eval_result", 3));
    h.show({{"b", other, {}}, {"a", s, {}}});
    REQUIRE(a.at("eval_result", 3));
    CHECK(a.at("eval_result", 3)->second.element(0) == 1);

    // The end of the instrument covers the run that shows and each earlier run.
    h.select_run("second");
    h.append_view("live:eval.classification", 5, filled({1}, 2));
    h.show({{"b", other, {}}});
    h.forget("a");
    h.show({{"b", other, {}}, {"a", s, {}}});
    CHECK_FALSE(a.at("eval_result", 5));
    h.select_run("first");
    CHECK_FALSE(a.at("eval_result", 3));
}

TEST_CASE("the budget drops the evaluations of a closed instrument first, then the oldest run") {
    const auto evaluates = parse(std::string(kHead) +
                                 "[[source]]\nid = \"eval_result\"\ncatalog = \"live:eval.classification\"\nhistory = 64\n");
    const auto trains = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n");
    constexpr std::uint64_t unit = 4096;
    const auto units = [](std::int64_t n) { return filled({n * std::int64_t(unit) / 4}, 1); };
    StepHistory h(17 * unit);
    InstrumentHistory closed(h, "closed");
    // The run before holds 4 units: the raw view and the ring of the source.
    h.select_run("before");
    h.show({{"open", trains, {}}});
    h.append_view("live:act", 1, units(2));
    // This run holds the reply of the evaluation twice, 2 units, and the closed instrument owns one of them.
    h.select_run("now");
    h.show({{"open", trains, {}}, {"closed", evaluates, {}}});
    h.append_view("live:eval.classification", 1, units(1));
    h.show({{"open", trains, {}}});
    REQUIRE(h.retained_bytes() == 6 * unit);
    const auto train_to = [&](int last) {
        for (int step = 1; step <= last; ++step) h.append_view("live:act", step, units(2));   // 4 units each
    };
    const auto reopen = [&] { h.show({{"open", trains, {}}, {"closed", evaluates, {}}}); };
    SUBCASE("the budget holds all") {
        train_to(2);
        CHECK(h.retained_bytes() == 14 * unit);
        reopen();
        CHECK(closed.at("eval_result", 1));
        h.select_run("before");
        CHECK(h.at("act", 1));
    }
    SUBCASE("the evaluations go first") {
        train_to(3);
        CHECK(h.retained_bytes() == 17 * unit);
        reopen();
        CHECK_FALSE(closed.at("eval_result", 1));
        h.select_run("before");
        CHECK(h.at("act", 1));
    }
    SUBCASE("then the oldest run goes, and the open instrument keeps its steps") {
        train_to(4);
        CHECK(h.retained_bytes() == 17 * unit);
        CHECK(h.window("act", 1, 4).size() == 4);
        h.select_run("before");
        CHECK_FALSE(h.at("act", 1));
    }
}

TEST_CASE("a run that becomes active again keeps the depth that the project asks now") {
    // Rule G3. Run a's raw ring begins before the project asks more than 64 steps; the project asks
    // 200 while run b is active, and run a then becomes active again: its raw ring keeps 200.
    const blueprint::Blueprint other = parse(std::string(kHead) +
        "[[source]]\nid = \"accuracy\"\ncatalog = \"live:accuracy\"\n");
    const blueprint::Blueprint kept = parse(std::string(kHead) +
        "[[source]]\nid = \"logits\"\ncatalog = \"live:probe.logits\"\nhistory = 200\n");
    StepHistory h;
    h.select_run("a");
    h.configure(other, "grand_tour");
    h.append_view("live:probe.logits", 1, filled({2}, 1));
    h.select_run("b");
    h.retain_depths(requested_depths(kept));
    h.select_run("a");
    for (int step = 2; step <= 150; ++step) h.append_view("live:probe.logits", step, filled({2}, float(step)));
    h.configure(kept, "kept_frames");
    const auto values = h.window("logits", 0, 150);
    REQUIRE(values.size() == 150);
    CHECK(values.front().first == 1);
}

TEST_CASE("the budget shortens the largest rings first") {
    // Every view shares this 64 KiB buffer. The history counts each retained
    // value, but the test allocates no large payload. Each large ring asks
    // for 125 MiB, below the per-source cap. Add enough rings to exceed the
    // total budget while the small ring retains all of its steps.
    ScopedEnv clear_override(caliper_env::kHistoryBudget, nullptr);
    StepHistory h;
    const std::uint64_t budget = h.budget_bytes();
    REQUIRE(budget >= kHistoryBudgetFloorBytes);

    const TensorData value = filled({16384}, 1);
    constexpr std::int64_t large_steps = 2000, small_steps = 64;
    const std::uint64_t step_bytes = value.nbytes();
    const std::uint64_t small_bytes = small_steps * step_bytes;
    const std::uint64_t large_bytes = large_steps * step_bytes;
    REQUIRE(large_bytes < kHistorySourceBytes);
    const std::size_t rings = (budget - small_bytes) / large_bytes + 1;
    REQUIRE(rings * large_bytes + small_bytes > budget);
    std::string toml = std::string(kHead) + "[[source]]\nid = \"small\"\ncatalog = \"live:b\"\nhistory = 64\n";
    for (std::size_t i = 1; i <= rings; ++i)
        toml += "[[source]]\nid = \"big" + std::to_string(i) + "\"\ncatalog = \"live:a\"\nhistory = 2000\n";
    const blueprint::Blueprint s = parse(toml);
    h.configure(s);
    for (std::int64_t step = 0; step < large_steps; ++step) {
        h.append("live:a", step, value);
        h.append("live:b", step, value);
    }
    std::map<std::string, KeptSource> kept;
    std::uint64_t total = 0;
    for (const KeptSource& k : h.kept()) {
        kept[k.id] = k;
        total += k.bytes;
    }
    REQUIRE(kept.size() == rings + 1);
    CHECK(total <= budget);
    CHECK(budget - total < rings * step_bytes);
    CHECK(kept["small"].steps == small_steps);
    CHECK(kept["small"].note.empty());
    const auto expected = static_cast<std::int64_t>((budget - small_bytes) / rings / step_bytes);
    REQUIRE(expected < large_steps);
    for (std::size_t i = 1; i <= rings; ++i) {
        const std::string id = "big" + std::to_string(i);
        CAPTURE(id);
        CHECK(kept[id].requested == large_steps);
        CHECK(kept[id].steps == expected);
        CHECK(kept[id].last == large_steps - 1);
        CHECK(kept[id].note.find(id) != std::string::npos);
    }
}

TEST_CASE("one raw source keeps at most 128 MiB and says which step keeps more") {
    // A raw activation uses 8 MiB per step. Its default 64 steps request
    // 512 MiB, above the per-source cap. The views share one buffer, and
    // the reduced source makes 16 KiB values.
    const TensorData value = filled({512, 4096}, 1);
    const blueprint::Blueprint s = parse(std::string(kHead) +
                               "[[source]]\nid = \"raw\"\ncatalog = \"live:mlp.act\"\n"
                               "[[source]]\nid = \"mean\"\ncatalog = \"live:mlp.act\"\n"
                               "[[source.transform]]\nop = \"reduce\"\nfn = \"mean\"\naxis = 0\n");
    StepHistory h;
    h.configure(s);
    for (int step = 1; step <= 64; ++step) h.append("live:mlp.act", step, value);
    std::map<std::string, KeptSource> kept;
    for (const KeptSource& k : h.kept()) kept[k.id] = k;
    REQUIRE(kept.size() == 2);
    CHECK(kHistorySourceBytes == std::uint64_t(128) << 20);
    CHECK(kept["raw"].requested == kDefaultLiveDepth);
    CHECK(kept["raw"].steps == (std::int64_t)(kHistorySourceBytes / value.nbytes()));
    CHECK(kept["raw"].steps == 16);
    CHECK(kept["raw"].bytes <= kHistorySourceBytes);
    CHECK(kept["raw"].last == 64);
    CHECK(kept["raw"].note.find("The source raw keeps 16 of its 64 steps") == 0);
    CHECK(kept["raw"].note.find("reduce step") != std::string::npos);
    CHECK(kept["mean"].steps == 64);
    CHECK(kept["mean"].note.empty());
}

TEST_CASE("the cursor is live, holds at the nearest kept step, steps, plays and clamps") {
    const blueprint::Blueprint s = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 3\n"
                                                    "[[control]]\nid = \"t\"\nkind = \"transport\"\nbind = \"cursor\"\n"
                                                    "options = { speed = 20 }\n");
    StepHistory h;
    h.configure(s);
    CHECK(h.cursor().live);
    CHECK(h.cursor().speed == doctest::Approx(20));
    for (int step : {10, 20, 30}) h.append("live:act", step, filled({1}, float(step)));
    CursorState c = h.cursor();
    CHECK(c.live);
    CHECK(c.step == 30);
    CHECK(c.first == 10);
    CHECK(c.latest == 30);

    CursorState want = c;
    want.live = false;
    want.step = 14;
    c = h.set_cursor(want);
    CHECK_FALSE(c.live);
    CHECK(c.step == 10);   // the nearest kept step
    c = h.step_cursor(1);
    CHECK(c.step == 20);
    c = h.step_cursor(-5);
    CHECK(c.step == 10);
    c = h.step_cursor(100);
    CHECK(c.step == 30);
    CHECK_FALSE(c.live);

    // A held cursor stays while the run goes on, until its step falls out.
    want = h.cursor();
    want.step = 10;
    h.set_cursor(want);
    h.append("live:act", 40, filled({1}, 40));
    CHECK(h.cursor().step == 20);   // 10 fell out: the cursor moved to first
    CHECK(h.cursor().latest == 40);

    // Play moves at the speed and goes live at the newest step.
    want = h.cursor();
    want.playing = true;
    c = h.set_cursor(want);
    CHECK(c.playing);
    h.tick(0.5);   // 10 steps at 20 a second
    CHECK(h.cursor().step == 30);
    h.tick(1.0);
    CHECK(h.cursor().live);
    CHECK(h.cursor().step == 40);
    CHECK_FALSE(h.cursor().playing);

    want = h.cursor();
    want.live = true;
    CHECK(h.set_cursor(want).step == 40);
}

TEST_CASE("history memory of the default depth" * doctest::skip(std::getenv(caliper_env::kHistoryMeasure) == nullptr)) {
    // Measured under /usr/bin/time -l: the default 64 steps of one raw
    // hidden activation of the small (256, 1024) and the medium (512, 4096)
    // multilayer perceptron, each value a fresh copy as the live catalog
    // makes one per snapshot.
    const std::string size = std::getenv(caliper_env::kHistoryMeasure);
    const std::vector<std::int64_t> shape =
        size == "medium" ? std::vector<std::int64_t>{512, 4096} : std::vector<std::int64_t>{256, 1024};
    const blueprint::Blueprint s = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\n");
    StepHistory h;
    h.configure(s);
    for (int step = 0; step < 80; ++step) h.append("live:act", step, filled(shape, float(step)));
    const KeptSource k = h.kept().front();
    MESSAGE("history " << size << ": " << k.steps << " steps, " << k.bytes << " bytes");
    CHECK(k.steps == kDefaultLiveDepth);
}

TEST_CASE("a live series keeps its newest value at each step only for a source that states history") {
    const blueprint::Blueprint s = parse(std::string(kHead) +
                               "[[source]]\nid = \"loss\"\ncatalog = \"live:loss\"\nhistory = 2048\n"
                               "[[source]]\nid = \"plain\"\ncatalog = \"live:loss\"\n");
    StepHistory h;
    h.configure(s);
    for (int step = 1; step <= 5; ++step) h.append_series("live:loss", step * 10, 1.0 / step);
    std::map<std::string, KeptSource> kept;
    for (const KeptSource& k : h.kept()) kept[k.id] = k;
    CHECK(kept["loss"].steps == 5);
    CHECK(kept["loss"].first == 10);
    CHECK(kept["loss"].last == 50);
    CHECK(kept["plain"].steps == 0);
    const auto at = h.at("loss", 35);
    REQUIRE(at);
    CHECK(at->first == 30);
    CHECK(at->second.rank() == 0);
    CHECK(at->second.element(0) == doctest::Approx(1.0 / 3));
}

TEST_CASE("a deeper source takes the earlier steps from the raw view, also from a shorter source of the same chain") {
    const auto with_depth = [](int depth) {
        return parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = " +
                     std::to_string(depth) + "\n");
    };
    StepHistory h;
    h.retain_depths({{"live:act", 16}});
    h.configure(with_depth(16), "deep");
    for (int step = 1; step <= 10; ++step) h.append_view("live:act", step, filled({1}, float(step)));
    REQUIRE(h.kept_steps().size() == 10);
    h.configure(with_depth(4), "short");
    CHECK(h.kept_steps() == std::vector<std::int64_t>{7, 8, 9, 10});
    h.configure(with_depth(16), "deep");
    CHECK(h.kept_steps().size() == 10);
    REQUIRE(h.at("act", 2));
    CHECK(h.at("act", 2)->second.element(0) == 2);

    // An edit of the depth in the same instrument.
    h.configure(with_depth(4), "deep");
    CHECK(h.kept_steps().size() == 4);
    h.configure(with_depth(8), "deep");
    CHECK(h.kept_steps().size() == 8);
}

TEST_CASE("a staged edit keeps rings only for the sources that it changes, and its instrument takes them") {
    const auto text = [](int depth, const char* evaluation) {
        return parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 8\n"
                     "[[source]]\nid = \"reply\"\ncatalog = \"live:eval.reply\"\nhistory = " + std::to_string(depth) + "\n" +
                     (*evaluation ? std::string("[[source]]\nid = \"second\"\ncatalog = \"") + evaluation + "\"\nhistory = 8\n" : ""));
    };
    StepHistory h;
    InstrumentHistory window(h, "a"), edit(h, "a", true);
    h.show({{"a", text(8, ""), {}}});
    for (int step = 1; step <= 4; ++step) {
        h.append_view("live:act", step, filled({4}, float(step)));
        h.append_view("live:eval.reply", step, filled({4}, float(step)));
    }
    const std::uint64_t before = h.retained_bytes();
    h.show({{"a", text(8, ""), {}}, {"a", text(8, ""), {}, true}});
    CHECK(h.retained_bytes() == before);   // an edit that changes no source adds nothing
    CHECK(edit.kept().size() == 2);
    CHECK(edit.at("reply", 2)->second.element(0) == 2);

    // The edit lowers one depth and adds a source of evaluations.
    h.show({{"a", text(8, ""), {}}, {"a", text(2, "live:eval.second"), {}, true}});
    h.append_view("live:eval.second", 5, filled({4}, 50));
    CHECK(window.window("reply", 1, 5).size() == 4);
    CHECK(edit.window("reply", 1, 5).size() == 2);
    CHECK(edit.at("second", 5)->second.element(0) == 50);
    CHECK(edit.kept_steps() == std::vector<std::int64_t>{1, 2, 3, 4, 5});
    CHECK(window.kept_steps() == std::vector<std::int64_t>{1, 2, 3, 4});

    SUBCASE("the instrument takes the edit") {
        h.show({{"a", text(2, "live:eval.second"), {}}});
        CHECK(window.window("reply", 1, 5).size() == 2);
        REQUIRE(window.at("second", 5));
        CHECK(window.at("second", 5)->second.element(0) == 50);
    }
    SUBCASE("the edit goes") {
        h.show({{"a", text(8, ""), {}}});
        CHECK(window.window("reply", 1, 5).size() == 4);
        CHECK_FALSE(window.at("second", 5));
        // The next edit starts without the replies of the first one.
        h.show({{"a", text(8, ""), {}}, {"a", text(8, "live:eval.second"), {}, true}});
        CHECK_FALSE(edit.at("second", 5));
    }
}

TEST_CASE("each shown instrument reads the one cursor within its own steps, and a read changes nothing") {
    const auto deep = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 16\n");
    const auto shallow = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 4\n");
    // Its panel needs a sample of a view that has not arrived yet.
    const auto waiting = parse(std::string(kHead) + R"(
[[source]]
id = "late"
catalog = "live:late"
history = 8
[[source]]
id = "path"
from = "late"
transform = [{ op = "window", steps = 8 }]
)" + session_test::panel_text("chart", "ui", "path = \"path\""));
    StepHistory h;
    InstrumentHistory a(h, "a"), b(h, "b"), c(h, "c");
    h.show({{"a", deep, {}}, {"b", shallow, {}}, {"c", waiting, {}}});
    for (int step = 1; step <= 10; ++step) h.append_view("live:act", step, filled({1}, float(step)));

    CursorState want = a.cursor();
    CHECK(want.first == 1);
    want.live = false;
    want.step = 2;
    CHECK(a.set_cursor(want).step == 2);
    CHECK(b.cursor().step == 7);
    CHECK(b.cursor().first == 7);
    CHECK_FALSE(b.cursor().live);
    CHECK(c.cursor().live);
    CHECK(c.cursor().step == 10);
    CHECK(a.cursor().step == 2);   // the reads of the other two left it
    CHECK(h.cursor().step == 2);

    // The app window shows b and then a again: no command, thus the held step returns.
    h.show({{"b", shallow, {}}, {"c", waiting, {}}});
    CHECK(h.cursor().step == 7);
    h.show({{"a", deep, {}}, {"b", shallow, {}}, {"c", waiting, {}}});
    CHECK(h.cursor().step == 2);

    // The sample arrives, and the held step applies to c.
    h.append_view("live:late", 10, filled({1}, 1));
    CHECK_FALSE(c.cursor().live);
    CHECK(c.cursor().step == 10);

    // A move starts at the step that its instrument shows, and it is the new step for all.
    CHECK(b.step_cursor(1).step == 8);
    CHECK(a.cursor().step == 8);
    CHECK(a.step_cursor(-3).step == 5);
    CHECK(b.cursor().step == 7);

    // Play moves from the earliest step that an instrument shows. The app window shows b from step 7 on.
    want = a.cursor();
    want.playing = true;
    want.speed = 1;
    a.set_cursor(want);
    h.tick(1);
    CHECK(h.cursor().step == 6);
    h.show({{"b", shallow, {}}, {"a", deep, {}}});
    CHECK(h.cursor().step == 7);
    h.tick(1);
    CHECK(a.cursor().step == 7);
    CHECK(h.cursor().step == 7);
    h.tick(1);
    CHECK(a.cursor().step == 8);
    CHECK(h.cursor().step == 8);
    CHECK(h.cursor().playing);
}

TEST_CASE("an explicit run change starts a fresh history and releases the held cursor") {
    const blueprint::Blueprint s = parse(std::string(kHead) +
                               "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 3\n"
                               "[[source]]\nid = \"other\"\ncatalog = \"live:other\"\nhistory = 3\n");
    StepHistory h;
    h.configure(s);
    for (int step : {100, 101, 102, 103}) {
        h.append("live:act", step, filled({1}, float(step)));
        h.append("live:other", step, filled({1}, float(step)));
    }
    CHECK(h.kept_steps() == std::vector<std::int64_t>{101, 102, 103});
    CursorState held = h.cursor();
    held.live = false;
    held.step = 102;
    h.set_cursor(held);
    REQUIRE_FALSE(h.cursor().live);

    h.append("live:act", 0, filled({1}, 0));
    CHECK(h.kept_steps() == std::vector<std::int64_t>{101, 102, 103});
    CHECK(h.cursor().step == 102);
    h.select_run("second");
    for (int step : {0, 1}) h.append("live:act", step, filled({1}, float(step)));
    CHECK(h.kept_steps() == std::vector<std::int64_t>{0, 1});
    CHECK(h.at("act", 1)->second.element(0) == doctest::Approx(1));
    CHECK_FALSE(h.at("other", 103));
    CursorState c = h.cursor();
    CHECK(c.live);
    CHECK(c.latest == 1);
    CHECK(c.first == 0);
    CHECK(c.step == 1);
    // The other view of the new run continues in the same epoch.
    h.append("live:other", 1, filled({1}, 1));
    for (int step : {2, 3, 4, 5}) h.append("live:act", step, filled({1}, float(step)));
    CHECK(h.window("act", 0, 10).size() == 3);
    CHECK(h.window("act", 0, 10).front().first == 3);
    CHECK(h.at("other", 1).has_value());
    CHECK(h.cursor().latest == 5);
    // A step that repeats the newest is a later value of that step, not a restart.
    h.append("live:act", 5, filled({1}, 50));
    CHECK(h.kept_steps().size() == 4);
}

TEST_CASE("a correction to an earlier sample preserves the held cursor and later steps") {
    const blueprint::Blueprint s = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 8\n");
    StepHistory h;
    h.configure(s);
    for (int step : {10, 20, 30, 40, 50}) h.append("live:act", step, filled({1}, float(step)));
    CursorState held = h.cursor();
    held.live = false;
    held.step = 20;
    h.set_cursor(held);
    h.append("live:act", 30, filled({1}, 300));
    CHECK(h.kept_steps() == std::vector<std::int64_t>{10, 20, 30, 40, 50});
    CHECK(h.at("act", 35)->second.element(0) == doctest::Approx(300));
    CHECK_FALSE(h.cursor().live);
    CHECK(h.cursor().step == 20);
    CHECK(h.cursor().latest == 50);
    h.append("live:act", 31, filled({1}, 31));
    CHECK(h.kept_steps() == std::vector<std::int64_t>{10, 20, 30, 31, 40, 50});
}

// The nearest kept step of a held cursor compares distances that do not fit a
// signed 64-bit value: the step 100 between the stamps -2^63 + 10 and
// 2^63 - 10 is nearer the upper one.
TEST_CASE("the nearest kept step is exact for stamps far apart") {
    const blueprint::Blueprint s = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 3\n");
    StepHistory h;
    h.configure(s);
    const std::int64_t low = std::numeric_limits<std::int64_t>::min() + 10;
    const std::int64_t high = std::numeric_limits<std::int64_t>::max() - 10;
    h.append("live:act", low, filled({1}, 1));
    h.append("live:act", high, filled({1}, 2));
    CursorState want = h.cursor();
    want.live = false;
    want.step = 100;
    CHECK(h.set_cursor(want).step == high);
    want.step = -100;
    CHECK(h.set_cursor(want).step == low);
}


TEST_CASE("resource history leaves 256 MiB for sources at the full piece budget floor") {
    CHECK(kHistoryBudgetFloorBytes == std::uint64_t(768) << 20);
    CHECK(kHistoryBudgetBytes == kHistoryBudgetFloorBytes);
    CHECK(kHistoryResourceBytes == std::uint64_t(512) << 20);
    CHECK(kHistoryBudgetFloorBytes - kHistoryResourceBytes == std::uint64_t(256) << 20);
    CHECK(kHistorySourceBytes == std::uint64_t(128) << 20);
}

TEST_CASE("history budget scales with RAM without a ceiling and honors CALIPER_HISTORY_BUDGET") {
    constexpr std::uint64_t kGiB = std::uint64_t(1) << 30;
    {
        ScopedEnv clear_override(caliper_env::kHistoryBudget, nullptr);
        CHECK(history_budget_bytes(0) == kHistoryBudgetFloorBytes);
        CHECK(history_budget_bytes(8 * kGiB) == kHistoryBudgetFloorBytes);
        const std::uint64_t ram64 = 64 * kGiB;
        const std::uint64_t ram256 = 256 * kGiB;
        CHECK(history_budget_bytes(ram64) == static_cast<std::uint64_t>(static_cast<double>(ram64) * 0.02));
        CHECK(history_budget_bytes(ram256) == static_cast<std::uint64_t>(static_cast<double>(ram256) * 0.02));
        CHECK(history_budget_bytes(ram256) > history_budget_bytes(ram64));
    }
    {
        ScopedEnv set_override(caliper_env::kHistoryBudget, "2GiB");
        CHECK(history_budget_bytes() == std::uint64_t(2) << 30);
        StepHistory h;
        CHECK(h.budget_bytes() == std::uint64_t(2) << 30);
    }
    {
        ScopedEnv bad_override(caliper_env::kHistoryBudget, "not-a-size");
        CHECK(history_budget_bytes(0) == kHistoryBudgetFloorBytes);
    }
}

TEST_CASE("the instrument cursor starts when every kept panel source can serve it") {
    const blueprint::Blueprint s = parse(std::string(kHead) + R"(
[[source]]
id = "probe"
catalog = "live:probe"
history = 8

[[source]]
id = "trajectory"
from = "probe"
transform = [{ op = "window", steps = 8 }]

[[source]]
id = "accuracy"
catalog = "live:accuracy"
history = 4096

[[source]]
id = "labels"
catalog = "live:labels"
history = 0

[[source]]
id = "reply"
catalog = "live:eval.reply"
history = 4

[[panel]]
id = "class_projection"
primitive = "ui"
bind = { logits = "probe", labels = "labels", trajectory = "trajectory" }

[[panel]]
id = "digit_inspector"
primitive = "ui"
bind = { logits = "probe", trajectory = "trajectory", accuracy = "accuracy", reply = "reply" }
)");
    StepHistory h;
    h.configure(s, "class_separation");
    h.append_view("live:labels", 0, filled({1}, 7));
    h.append_series("live:accuracy", 295, 0.9);
    h.append_view("live:probe", 296, filled({1}, 296));
    for (int step = 296; step < 400; ++step) h.append_series("live:accuracy", step, 0.9);
    h.append_view("live:probe", 400, filled({1}, 400));
    h.append_view("live:labels", 400, filled({1}, 7));
    h.append_view("live:eval.reply", 400, filled({1}, 1));

    REQUIRE(h.at("accuracy", 295));
    CHECK_FALSE(h.at("probe", 295));
    CHECK(h.cursor().first == 296);
    std::vector<std::int64_t> expected;
    for (int step = 296; step <= 400; ++step) expected.push_back(step);
    CHECK(h.kept_steps() == expected);
    CursorState wanted = h.cursor();
    wanted.live = false;
    wanted.step = 0;
    CHECK(h.set_cursor(wanted).step == 296);
    CHECK(h.step_cursor(-1).step == 296);
    const CursorState next = h.step_cursor(1);
    CHECK(next.step == 297);
    REQUIRE(h.at("probe", next.step));
    CHECK(h.at("probe", next.step)->first == 296);
    REQUIRE(h.window("probe", 0, next.step).size() == 1);
    CHECK(h.window("probe", 0, next.step).front().first == 296);
    CHECK(h.at("accuracy", next.step)->first == 297);

    blueprint::Blueprint independent = s;
    for (auto& panel : independent.panels) panel.bind.erase("trajectory");
    h.configure(independent, "class_separation");
    expected.insert(expected.begin(), 295);
    CHECK(h.kept_steps() == expected);
    CHECK(h.set_cursor(wanted).step == 295);
}

TEST_CASE("the UI history range follows the current window references and leaves independent plots alone") {
    const blueprint::Blueprint s = parse(std::string(kHead) + R"(
[[source]]
id = "probe"
catalog = "live:probe"

[[source]]
id = "other"
catalog = "live:other"

[[source]]
id = "first_window"
from = "probe"
transform = [{ op = "window", start = { state = "start" }, stop = { state = "stop" } }]

[[source]]
id = "other_window"
from = "other"
transform = [{ op = "window", start = { state = "start" }, stop = { state = "stop" } }]

[[source]]
id = "relative_window"
from = "probe"
transform = [{ op = "window", start = { state = "cursor" } }]

[[source]]
id = "not_published"
catalog = "live:not_published"
history = 8

[[source]]
id = "accuracy"
catalog = "live:accuracy"
history = 32

[[state]]
id = "probe_choice"
type = "text"
default = "first_window"
choices = ["first_window", "other_window"]

[[state]]
id = "start"
type = "integer"
default = 12

[[state]]
id = "stop"
type = "integer"
default = 100

[[panel]]
id = "projection"
primitive = "ui"
bind = { trajectory = { state = "probe_choice" } }

[[panel]]
id = "inspector"
primitive = "ui"
bind = { accuracy = "accuracy", relative = "relative_window" }

[[panel]]
id = "independent"
primitive = "heatmap"
bind = { values = "not_published" }

[[panel]]
id = "independent_ui"
primitive = "ui"
bind = { values = "not_published" }
)");
    ValueStore values;
    values.reset(s);
    StepHistory h;
    h.configure(s, "class", &values);
    h.append_series("live:accuracy", 0, 0.2);
    for (int step : {10, 30, 90}) h.append_view("live:probe", step, filled({1}, float(step)));
    for (int step : {50, 70, 80}) h.append_view("live:other", step, filled({1}, float(step)));
    CHECK(h.kept_steps() == std::vector<std::int64_t>{30, 50, 70, 80, 90});

    CursorState wanted = h.cursor();
    wanted.live = false;
    wanted.step = 30;
    CHECK(h.set_cursor(wanted).step == 30);
    REQUIRE(values.set_state("start", 55, "test", CommandOrigin::ui, nullptr).ok());
    CHECK(h.cursor().step == 90);
    CHECK(h.kept_steps() == std::vector<std::int64_t>{90});
    const auto snapshot = h.clone();

    REQUIRE(values.set_state("stop", 80, "test", CommandOrigin::ui, nullptr).ok());
    CHECK(h.kept_steps().empty());
    REQUIRE(values.set_state("probe_choice", "other_window", "test", CommandOrigin::ui, nullptr).ok());
    CHECK(h.kept_steps() == std::vector<std::int64_t>{70, 80, 90});
    CHECK(h.set_cursor(wanted).step == 70);
    REQUIRE(h.window("other", 55, 70).size() == 1);
    CHECK(h.window("other", 55, 70).front().first == 70);
    CHECK(snapshot->kept_steps() == std::vector<std::int64_t>{90});
}

TEST_CASE("the transport speed of the blueprint holds when the run changes, and a speed the person set stays with its run") {
    const blueprint::Blueprint s = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 3\n"
                                                    "[[control]]\nid = \"t\"\nkind = \"transport\"\nbind = \"cursor\"\n"
                                                    "options = { speed = 2 }\n");
    StepHistory h;
    h.configure(s);
    h.select_run("first");
    CHECK(h.cursor().speed == doctest::Approx(2));
    CursorState want = h.cursor();
    want.speed = 5;
    h.set_cursor(want);
    CHECK(h.cursor().speed == doctest::Approx(5));
    h.select_run("second");
    CHECK(h.cursor().speed == doctest::Approx(2));
    h.select_run("first");
    CHECK(h.cursor().speed == doctest::Approx(5));
}

TEST_CASE("a stamped series keeps each value of its content at its own step") {
    const blueprint::Blueprint s = parse(std::string(kHead) +
                               "[[source]]\nid = \"loss\"\ncatalog = \"live:loss\"\nhistory = 65536\n"
                               "[[source]]\nid = \"plain\"\ncatalog = \"live:loss\"\n");
    StepHistory h;
    h.configure(s, "grand_tour");

    h.sync_series("live:loss", {0, 1, 4, 9}, {10, 20, 50, 60}, 0, h.epoch());

    std::map<std::string, KeptSource> kept;
    for (const KeptSource& k : h.kept()) kept[k.id] = k;
    CHECK(kept["loss"].steps == 4);
    CHECK(kept["loss"].first == 0);
    CHECK(kept["loss"].last == 9);
    CHECK(kept["plain"].steps == 0);
    REQUIRE(h.at("loss", 0));
    CHECK(h.at("loss", 0)->second.element(0) == doctest::Approx(10));
    REQUIRE(h.at("loss", 1));
    CHECK(h.at("loss", 1)->second.element(0) == doctest::Approx(20));
    REQUIRE(h.at("loss", 4));
    CHECK(h.at("loss", 4)->second.element(0) == doctest::Approx(50));
    REQUIRE(h.at("loss", 9));
    CHECK(h.at("loss", 9)->second.element(0) == doctest::Approx(60));

    // A full 400-point batch is retained in both the source ring and the raw view ring.
    StepHistory h400;
    h400.retain_depths(requested_depths(s));
    h400.configure(s, "grand_tour");
    std::vector<float> vals400(400);
    std::vector<std::int64_t> steps400(400);
    for (int i = 0; i < 400; ++i) {
        vals400[i] = float(i) * 0.25f;
        steps400[i] = i;
    }
    h400.sync_series("live:loss", steps400, vals400, 0, h400.epoch());
    CHECK(h400.window("loss", 0, 400).size() == 400);
    // Switching away and reopening rebuilds all 400 steps from the raw view ring.
    h400.configure(parse(kHead), "other");
    h400.configure(s, "grand_tour");
    const auto rebuilt = h400.window("loss", 0, 400);
    REQUIRE(rebuilt.size() == 400);
    CHECK(rebuilt.front().first == 0);
    CHECK(rebuilt.back().first == 399);
    CHECK(rebuilt.back().second.element(0) == doctest::Approx(399.0f * 0.25f));
}

namespace {

const char* kSeriesBlueprint = "[[source]]\nid = \"loss\"\ncatalog = \"live:loss\"\nhistory = 65536\n";

// One value for each stamp of a tail: ten times the step.
std::vector<float> values_for(const std::vector<std::int64_t>& tail) {
    std::vector<float> out;
    for (const std::int64_t step : tail) out.push_back(float(step) * 10);
    return out;
}

std::vector<std::int64_t> steps_of(const StepHistory& h, const std::string& source) {
    std::vector<std::int64_t> out;
    for (const auto& [step, value] : h.window(source, std::numeric_limits<std::int64_t>::min() + 1,
                                              std::numeric_limits<std::int64_t>::max()))
        out.push_back(step);
    return out;
}

}  // namespace

TEST_CASE("a source bound after the series arrived receives every step at the next sync") {
    // No instrument is open and the project asks for nothing: the raw ring keeps 64 steps.
    StepHistory h;
    std::vector<std::int64_t> steps(400);
    std::vector<float> values(400);
    for (int i = 0; i < 400; ++i) {
        steps[i] = i;
        values[i] = float(i);
    }
    h.sync_series("live:loss", steps, values, 0, h.epoch());
    CHECK(steps_of(h, "live:loss").size() == 64);

    // The instrument opens. A sync that reports no change fills its ring from step 0.
    h.configure(parse(std::string(kHead) + kSeriesBlueprint), "late");
    h.sync_series("live:loss", steps, values, steps.size(), h.epoch());
    const auto kept = h.window("loss", 0, 399);
    REQUIRE(kept.size() == 400);
    CHECK(kept.front().first == 0);
    CHECK(kept.front().second.element(0) == 0);
    CHECK(kept.back().second.element(0) == 399);

    // A live value then costs only its own entry.
    steps.push_back(400);
    values.push_back(400);
    h.sync_series("live:loss", steps, values, 400, h.epoch());
    CHECK(h.window("loss", 0, 400).size() == 401);
}

TEST_CASE("late series values preserve later steps of all sources") {
    StepHistory h;
    h.configure(parse(std::string(kHead) + kSeriesBlueprint +
                      "[[source]]\nid = \"other\"\ncatalog = \"live:other\"\nhistory = 64\n"),
                "rewound");
    CHECK(h.series_events("live:other", {}, {0, 9}, values_for({0, 9}), h.epoch()));
    h.sync_series("live:other", {0, 9}, {1, 2}, 0, h.epoch());
    CHECK(h.series_events("live:loss", {}, {0, 5}, values_for({0, 5}), h.epoch()));
    h.sync_series("live:loss", {0, 5}, {10, 15}, 0, h.epoch());
    CHECK(h.series_events("live:loss", {}, {7, 1, 2}, values_for({7, 1, 2}), h.epoch()));
    h.sync_series("live:loss", {1, 2}, {31, 32}, 0, h.epoch());
    CHECK(steps_of(h, "loss") == std::vector<std::int64_t>{0, 1, 2, 5, 7});
    CHECK(steps_of(h, "other") == std::vector<std::int64_t>{0, 9});
    CHECK(h.cursor().latest == 9);
}

TEST_CASE("the corrections of a series replace and erase kept steps without a new epoch") {
    StepHistory h;
    h.configure(parse(std::string(kHead) + kSeriesBlueprint), "events");
    h.series_events("live:loss", {}, {0, 1, 4}, values_for({0, 1, 4}), h.epoch());
    h.sync_series("live:loss", {0, 1, 4}, {10, 11, 14}, 0, h.epoch());
    // The value at step 4 moves to step 2: step 4 goes, and the next value at step 3 is no restart.
    SeriesCorrections moved;
    moved.values = {{4, std::nullopt}, {2, 14.0f}};
    CHECK(h.series_events("live:loss", moved, {3}, values_for({3}), h.epoch()));
    CHECK(steps_of(h, "loss") == std::vector<std::int64_t>{0, 1, 2, 3});
    CHECK(h.at("loss", 2)->second.element(0) == 14);
}

TEST_CASE("a content that begins later keeps the steps that the rings hold") {
    StepHistory h;
    h.configure(parse(std::string(kHead) + kSeriesBlueprint), "attached_again");
    h.sync_series("live:loss", {0, 1, 2, 3, 4, 5}, {0, 1, 2, 3, 4, 5}, 0, h.epoch());
    // Another attachment holds only the steps from 3 on, without step 4. The call erases nothing:
    // only a correction or a new epoch takes a kept step away.
    h.sync_series("live:loss", {3, 5, 6}, {30, 50, 60}, 0, h.epoch());
    CHECK(steps_of(h, "loss") == std::vector<std::int64_t>{0, 1, 2, 3, 4, 5, 6});
    CHECK(h.at("loss", 3)->second.element(0) == 30);
}

TEST_CASE("a series that the budget cuts short names its first kept step") {
    // Each kept value is one f32. A budget of 64 bytes holds 8 steps in each of the two rings.
    StepHistory h(64);
    h.configure(parse(std::string(kHead) + kSeriesBlueprint), "short");
    std::vector<std::int64_t> steps(100);
    std::vector<float> values(100);
    for (int i = 0; i < 100; ++i) {
        steps[i] = i;
        values[i] = float(i);
    }
    const SeriesSync kept = h.sync_series("live:loss", steps, values, 0, h.epoch());
    const auto ring = steps_of(h, "loss");
    REQUIRE_FALSE(ring.empty());
    CHECK(ring.size() < 100);
    CHECK(ring.back() == 99);
    REQUIRE(kept.budget_first);
    CHECK(*kept.budget_first == std::max(ring.front(), steps_of(h, "live:loss").front()));
    // The same content again changes nothing and reports the same.
    CHECK(h.sync_series("live:loss", steps, values, 100, h.epoch()).budget_first == kept.budget_first);
    CHECK(steps_of(h, "loss") == ring);
}

TEST_CASE("an update for the previous attachment cannot append or refill the new one") {
    StepHistory h;
    h.configure(parse(std::string(kHead) + kSeriesBlueprint), "stale");
    const auto seen = h.epoch();
    h.sync_series("live:loss", {0, 5, 9}, {0, 5, 9}, 0, seen);
    SUBCASE("new attachment") { h.clear(); }
    SUBCASE("another managed run") { h.select_run("second"); }
    REQUIRE(h.epoch() != seen);
    CHECK_FALSE(h.series_events("live:loss", {}, {10}, {10}, seen));
    CHECK(h.sync_series("live:loss", {0, 5, 9}, {0, 5, 9}, 3, seen).skipped);
    CHECK(steps_of(h, "loss").empty());
}

TEST_CASE("a late snapshot before, during or after a series update preserves all samples") {
    const std::string blueprint = std::string(kHead) + kSeriesBlueprint +
                                  "[[source]]\nid = \"other\"\ncatalog = \"live:other\"\nhistory = 64\n";
    const std::vector<std::int64_t> content{98, 99, 100, 101, 102};
    const std::vector<float> values{980, 990, 1000, 1010, 1020};
    for (const int when : {0, 1, 2}) {
        CAPTURE(when);
        StepHistory h;
        h.configure(parse(blueprint), "race");
        h.append("live:other", 200, filled({1}, 200));
        const auto epoch = h.epoch();
        h.series_events("live:loss", {}, {98, 99, 100}, {980, 990, 1000}, epoch);
        h.sync_series("live:loss", {98, 99, 100}, {980, 990, 1000}, 0, epoch);
        const auto late = [&] { h.append("live:other", 99, filled({1}, 99)); };
        if (when == 0) late();
        CHECK(h.series_events("live:loss", {}, {101, 102}, {1010, 1020}, epoch));
        if (when == 1) late();
        CHECK_FALSE(h.sync_series("live:loss", content, values, 5, epoch).skipped);
        if (when == 2) late();
        CHECK(steps_of(h, "loss") == content);
        CHECK(h.at("loss", 102)->second.element(0) == 1020);
        CHECK(h.cursor().latest == 200);
    }
}

TEST_CASE("a complete archive shares its exact byte budget with a late direct window") {
    const auto source = parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 3\n");
    auto a = filled({2, 10}, 1), b = filled({2, 10}, 2);
    StepHistory h(a.nbytes() + b.nbytes());
    REQUIRE(h.reserve_frames("live:act", h.budget_bytes()));
    CHECK_FALSE(h.reserve_frames("live:act", h.budget_bytes() + 1));
    h.refill_view("live:act", {{0, a}, {4, b}}, 0);
    h.configure(source);
    const auto window = h.window("act", 0, 4);
    REQUIRE(window.size() == 2);
    CHECK(window.front().second.data() == a.data());
    CHECK(window.back().second.data() == b.data());
    CHECK(h.retained_bytes() == h.budget_bytes());
    h.configure(parse(std::string(kHead) + "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 1\n"));
    CHECK(h.window("act", 0, 4).size() == 1);
    h.configure(source);
    CHECK(h.window("act", 0, 4).size() == 2);
    h.forget_view("live:act");
    CHECK(h.window("act", 0, 4).empty());
    CHECK(h.retained_bytes() == 0);
}

TEST_CASE("backfill after a live snapshot does not restart the run") {
    StepHistory h;
    h.append_view("live:act", 8, filled({2, 10}, 8));
    h.append_view("live:other", 9, filled({1}, 9));
    const auto epoch = h.epoch();
    h.refill_view("live:act", {{0, filled({2, 10}, 0)}, {4, filled({2, 10}, 4)}}, 0);
    CHECK(h.window("live:act", 0, 8).size() == 3);
    CHECK(h.window("live:other", 9, 9).size() == 1);
    CHECK(h.epoch() == epoch);
    h.append_view("live:act", 2, filled({2, 10}, 2));
    CHECK(h.epoch() == epoch);
    CHECK(h.window("live:act", 4, 8).size() == 2);
}

TEST_CASE("the list of the kept steps has the steps of the rings after each change, and an old list stays as it was") {
    // `deep` keeps each step, `short` loses its oldest one, and the resource thins its versions.
    const blueprint::Blueprint s = parse(std::string(kHead) +
                                         "[[source]]\nid = \"deep\"\ncatalog = \"live:deep\"\nhistory = 65536\n"
                                         "[[source]]\nid = \"short\"\ncatalog = \"live:short\"\nhistory = 12\n");
    blueprint::Program draw;
    draw.id = "draw";
    draw.piece = blueprint::PieceRef{"points", 1, "sha256:0", blueprint::PieceFrom::library};
    StepHistory h;
    h.retain_programs({draw});
    h.configure(s, "chart");
    std::mt19937 choice(7);   // a fixed seed, thus each run makes the same changes
    std::vector<std::pair<KeptSteps, std::vector<std::int64_t>>> old;
    std::int64_t step = 0;
    for (int change = 0; change < 600; ++change) {
        const std::int64_t earlier = step - static_cast<std::int64_t>(choice() % 30);
        switch (choice() % 9) {
            case 0: h.append("live:short", step, filled({1}, float(change))); break;    // the newest step again
            case 1: h.append("live:deep", earlier, filled({1}, float(change))); break;  // a late step
            case 2: h.append("live:short", earlier, filled({1}, float(change))); break;
            case 3: h.series_events("live:deep", {{{earlier, std::nullopt}}}, {}, {}, h.epoch()); break;
            case 4: h.select_run(choice() % 8 ? h.run() : h.run() == "a" ? "b" : "a"); break;
            case 5: {
                ResourceVersion v;
                v.step = step;
                v.bytes = std::make_shared<const std::vector<std::uint8_t>>(4);
                h.append_resource("draw", "points", 5, {}, std::move(v));
                break;
            }
            default:
                step += 1 + static_cast<std::int64_t>(choice() % 3);
                h.append("live:deep", step, filled({1}, float(change)));
                if (choice() % 2) h.append("live:short", step, filled({1}, float(change)));
        }
        const KeptSteps kept = h.kept_steps();
        // A copy of the history makes its list from nothing.
        REQUIRE(kept == h.clone()->kept_steps());
        if (!old.empty()) CHECK((kept.version() == old.back().first.version()) == (kept == old.back().first));
        old.emplace_back(kept, std::vector<std::int64_t>(kept.begin(), kept.end()));
    }
    for (const auto& [list, steps] : old) CHECK(list == steps);
}

TEST_CASE("a read of the kept steps goes over the new steps only, at each length of the list") {
    const blueprint::Blueprint s = parse(std::string(kHead) +
                                         "[[source]]\nid = \"loss\"\ncatalog = \"live:loss\"\nhistory = 65536\n"
                                         "[[source]]\nid = \"act\"\ncatalog = \"live:act\"\nhistory = 64\n");
    for (const std::int64_t n : {1000, 65535}) {
        CAPTURE(n);
        StepHistory h;
        h.configure(s);
        const TensorData value = filled({1}, 1);
        const auto put = [&](std::int64_t step) {
            h.append("live:loss", step, value);
            h.append("live:act", step, value);
        };
        const auto visits = [&] {
            const std::uint64_t before = h.visited_steps();
            const KeptSteps kept = h.kept_steps();
            return std::make_pair(h.visited_steps() - before, kept);
        };
        for (std::int64_t i = 0; i < n; ++i) put(i);
        const KeptSteps first = visits().second;
        CHECK(first.size() == static_cast<std::size_t>(n));
        CHECK(visits().first == 0);
        CHECK(visits().second.version() == first.version());
        // The next write overlaps a frame that still reads the earlier rings.
        const auto frame = h.read_view();
        // Each new step is one step of both sources. The step that `act` drops is one more, which `loss` still has.
        put(n);
        const auto [grown, second] = visits();
        CHECK(grown == 3);
        CHECK(second.back() == n);
        CHECK(first.back() == n - 1);
        CHECK(frame->kept_steps().back() == n - 1);
        // The list moved to a block with free space. The next step goes into that space.
        put(n + 1);
        const auto [added, third] = visits();
        CHECK(added == 3);
        CHECK(third.back() == n + 1);
        CHECK(third.end() == second.end() + 1);
    }
}

TEST_CASE("a change of retained depth alone keeps the live tensor revision") {
    StepHistory h;
    h.append_view("live:act", 1, filled({1}, 1));
    const auto frame = h.read_view();
    const auto before = frame->retained_root("live:act");
    REQUIRE(before);
    h.retain_depths({{"live:act", 2}});
    const auto after = h.retained_root("live:act");
    REQUIRE(after);
    CHECK(after->revision == before->revision);
}

TEST_CASE("a thread reads a list of kept steps while the history adds to the same block") {
    StepHistory h;
    h.configure(parse(std::string(kHead) + kSeriesBlueprint));
    for (std::int64_t i = 0; i < 1001; ++i) {
        h.append("live:loss", i, filled({1}, 1));
        h.kept_steps();
    }
    const KeptSteps kept = h.kept_steps();
    std::int64_t sum = 0;
    std::thread reader([&] { sum = std::accumulate(kept.begin(), kept.end(), std::int64_t(0)); });
    h.append("live:loss", 1001, filled({1}, 1));
    const KeptSteps next = h.kept_steps();
    reader.join();
    CHECK(sum == 500500);
    CHECK(next.begin() == kept.begin());
    CHECK(next.size() == 1002);
}

TEST_CASE("a history write shares untouched source and resource rings with earlier views") {
    StepHistory h;
    blueprint::Program draw;
    draw.id = "draw";
    draw.piece = blueprint::PieceRef{"points", 1, "sha256:0", blueprint::PieceFrom::library};
    h.retain_programs({draw});
    h.configure(parse(std::string(kHead) +
                      "[[source]]\nid = \"a\"\ncatalog = \"live:a\"\nhistory = 1\n"
                      "[[source]]\nid = \"b\"\ncatalog = \"live:b\"\nhistory = 1\n"));
    const auto stable = filled({1}, 2);
    h.append("live:a", 1, filled({1}, 1));
    h.append("live:b", 1, stable);
    ResourceVersion version;
    version.step = 1;
    version.bytes = std::make_shared<const std::vector<std::uint8_t>>(4);
    h.append_resource("draw", "points", 1, {}, version);
    const auto first = h.read_view();
    const auto tensor = stable.storage_owner();
    const auto sources = tensor.use_count();
    const auto resources = version.bytes.use_count();
    // Each copied entry adds an owner of its payload, even when it shares the bytes.
    h.append("live:a", 2, filled({1}, 3));
    CHECK(tensor.use_count() == sources);
    CHECK(version.bytes.use_count() == resources);
    const auto second = h.read_view();
    version.step = 2;
    h.append_resource("draw", "points", 1, {}, version);
    CHECK(tensor.use_count() == sources);
    h.append("live:b", 2, filled({1}, 4));
    REQUIRE(first->at("a", 2));
    REQUIRE(second->at("a", 2));
    CHECK(first->at("a", 2)->first == 1);
    CHECK(second->at("a", 2)->first == 2);
    REQUIRE(second->at("b", 2));
    CHECK(second->at("b", 2)->first == 1);
    REQUIRE(first->resource_at("draw/points", 2));
    REQUIRE(h.resource_at("draw/points", 2));
    CHECK(first->resource_at("draw/points", 2)->step == 1);
    CHECK(h.resource_at("draw/points", 2)->step == 2);
}
