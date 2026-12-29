// These tests check series history after late samples, stamp corrections and view restarts.
// A stamp identifies a sample of the selected run, independent of arrival order.
#include <doctest/doctest.h>

#include "runtime/catalog_providers/live_catalog.h"

#include <caliper/live_views.h>
#include <core/blueprint/format.h>
#include <core/session/history.h>

#include <optional>
#include <string>
#include <vector>

using namespace caliper_host;
using namespace caliper_builder;

namespace {

struct Restart {
    StepHistory history;
    LiveCatalog catalog;
    std::uint64_t updates = 0;
    Restart() : catalog(options()) {
        const auto parsed = blueprint::parse_toml(
            "caliper_blueprint = 4\n[[source]]\nid = 'act'\ncatalog = 'live:act'\nhistory = 64\n"
            "[[source]]\nid = 'quiet'\ncatalog = 'live:quiet'\nhistory = 64\n");
        REQUIRE(parsed.ok());
        history.configure(parsed.blueprint);
    }
    LiveCatalog::Options options() {
        LiveCatalog::Options o;
        o.history = &history;
        return o;
    }
    // One frame of a stamped series: its values are their indices in the view unless given.
    struct Series {
        std::string name;
        std::vector<std::int64_t> stamps;
        std::vector<float> values;
        std::uint64_t total = 0;
        std::optional<std::int64_t> histogram_step;   // a histogram view with this step stamp instead
    };
    static Series histogram(const std::string& name, std::int64_t step) {
        Series s;
        s.name = name;
        s.values = {1, 2};
        s.histogram_step = step;
        return s;
    }
    std::vector<std::vector<float>> held;
    void frame(std::vector<Series> list) {
        ++updates;
        held.clear();
        held.reserve(list.size());
        std::vector<LiveCatalog::ViewFrame> frames;
        for (Series& s : list) {
            if (s.values.empty())
                for (std::size_t i = 0; i < s.stamps.size(); ++i) s.values.push_back(float(i));
            held.push_back(s.values);
            LiveCatalog::ViewFrame f;
            f.name = s.name;
            if (s.histogram_step) {
                f.kind = CALIPER_LIVE_KIND_HISTOGRAM;
                f.updates = updates;
                f.has_payload = true;
                f.dtype = DType::f32;
                f.shape = {static_cast<std::int64_t>(held.back().size())};
                f.data = reinterpret_cast<const std::uint8_t*>(held.back().data());
                f.payload_bytes = held.back().size() * 4;
                f.step = s.histogram_step;
                frames.push_back(std::move(f));
                continue;
            }
            f.kind = CALIPER_LIVE_KIND_SERIES;
            f.updates = updates;
            f.has_payload = !s.stamps.empty();
            f.dtype = DType::f32;
            f.shape = {static_cast<std::int64_t>(held.back().size())};
            f.data = f.has_payload ? reinterpret_cast<const std::uint8_t*>(held.back().data()) : nullptr;
            f.payload_bytes = held.back().size() * 4;
            f.series_total = s.total ? s.total : held.back().size();
            f.series_steps = s.stamps;
            if (!s.stamps.empty() && s.stamps.back() != INT64_MIN) f.step = s.stamps.back();
            frames.push_back(std::move(f));
        }
        catalog.apply(true, "s1", frames);
    }
    // "step=value ..." of a source, then the cursor's newest step.
    std::string kept(const std::string& source) const {
        std::string out;
        for (const auto& [step, value] : history.window(source, 0, 1 << 20))
            out += std::to_string(step) + "=" + std::to_string(static_cast<long long>(value.element(0))) + " ";
        return out;
    }
    std::string state() const {
        return "act: " + kept("act") + "| quiet: " + kept("quiet") + "| latest " + std::to_string(history.cursor().latest);
    }
};

}  // namespace

#define EXPECT_STATE(r, expected)             \
    do {                                      \
        const std::string actual = (r).state(); \
        CHECK_MESSAGE(actual == std::string(expected), "state: \"" << actual << "\""); \
    } while (0)

TEST_CASE("late samples: a late sample in each of two series") {
    Restart r;
    r.frame({{"act", {0, 5}}, {"quiet", {0, 8}}});
    r.frame({{"act", {0, 5, 1, 2, 3, 4, 5, 6}}, {"quiet", {0, 8}}});
    EXPECT_STATE(r, "act: 0=0 1=2 2=3 3=4 4=5 5=6 6=7 | quiet: 0=0 8=1 | latest 8");
    r.frame({{"act", {0, 5, 1, 2, 3, 4, 5, 6}}, {"quiet", {0, 8, 3}}});
    r.frame({{"act", {0, 5, 1, 2, 3, 4, 5, 6}}, {"quiet", {0, 8, 3}}});
    EXPECT_STATE(r, "act: 0=0 1=2 2=3 3=4 4=5 5=6 6=7 | quiet: 0=0 3=2 8=1 | latest 8");
}

TEST_CASE("late samples: two series receive late samples in one frame") {
    Restart r;
    r.frame({{"act", {0, 5}}, {"quiet", {0, 8}}});
    r.frame({{"act", {0, 5, 1, 2, 3, 4}}, {"quiet", {0, 8, 1, 2}}});
    r.frame({{"act", {0, 5, 1, 2, 3, 4}}, {"quiet", {0, 8, 1, 2}}});
    EXPECT_STATE(r, "act: 0=0 1=2 2=3 3=4 4=5 5=1 | quiet: 0=0 1=2 2=3 8=1 | latest 8");
}

TEST_CASE("late samples: a later step arrives between corrections") {
    Restart r;
    r.frame({{"act", {0, 5}}, {"quiet", {0, 8}}});
    r.frame({{"act", {0, 5, 1, 2}}, {"quiet", {0, 8, 9}}});
    EXPECT_STATE(r, "act: 0=0 1=2 2=3 5=1 | quiet: 0=0 8=1 9=2 | latest 9");
    r.frame({{"act", {0, 5, 1, 2, 3, 4, 5, 6}}, {"quiet", {0, 8, 9, 3}}});
    r.frame({{"act", {0, 5, 1, 2, 3, 4, 5, 6}}, {"quiet", {0, 8, 9, 3}}});
    EXPECT_STATE(r, "act: 0=0 1=2 2=3 3=4 4=5 5=6 6=7 | quiet: 0=0 3=3 8=1 9=2 | latest 9");
}

TEST_CASE("late samples: the series with a late step is the second view of the frame") {
    Restart r;
    r.frame({{"quiet", {0}}, {"act", {0, 5}}});
    r.frame({{"quiet", {0, 2, 3}}, {"act", {0, 5, 1, 2, 3}}});
    r.frame({{"quiet", {0, 2, 3}}, {"act", {0, 5, 1, 2, 3}}});
    EXPECT_STATE(r, "act: 0=0 1=2 2=3 3=4 5=1 | quiet: 0=0 2=1 3=2 | latest 5");
}

TEST_CASE("late samples: the series with a late step is the first view of the frame") {
    Restart r;
    r.frame({{"act", {0, 5}}, {"quiet", {0}}});
    r.frame({{"act", {0, 5, 1, 2, 3}}, {"quiet", {0, 2, 3}}});
    r.frame({{"act", {0, 5, 1, 2, 3}}, {"quiet", {0, 2, 3}}});
    EXPECT_STATE(r, "act: 0=0 1=2 2=3 3=4 5=1 | quiet: 0=0 2=1 3=2 | latest 5");
}

TEST_CASE("late samples: a duplicate stamp and an independent series") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3, 4, 5}}, {"quiet", {2}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 3}}, {"quiet", {2, 6}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 3}}, {"quiet", {2, 6}}});
    EXPECT_STATE(r, "act: 0=0 1=1 2=2 3=6 4=4 5=5 | quiet: 2=0 6=1 | latest 6");
}

TEST_CASE("late samples: a correction after two late values") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3, 4, 5}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 3, 4}, {0, 1, 2, 3, 4, 5, 30, 40}}});
    EXPECT_STATE(r, "act: 0=0 1=1 2=2 3=30 4=40 5=5 | quiet: | latest 5");
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 3, 4}, {99, 1, 2, 3, 4, 5, 30, 40}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 3, 4}, {99, 1, 2, 3, 4, 5, 30, 40}}});
    EXPECT_STATE(r, "act: 0=99 1=1 2=2 3=30 4=40 5=5 | quiet: | latest 5");
}

TEST_CASE("correction: the lowest step of the view loses its stamp") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3}, {10, 11, 12, 13}}});
    r.frame({{"act", {INT64_MIN, 1, 2, 3}, {10, 11, 12, 13}}});
    EXPECT_STATE(r, "act: 1=11 2=12 3=13 | quiet: | latest 3");
}

TEST_CASE("correction: the lowest step of the view moves to the next step") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3}, {10, 11, 12, 13}}});
    r.frame({{"act", {1, 1, 2, 3}, {10, 11, 12, 13}}});
    EXPECT_STATE(r, "act: 1=11 2=12 3=13 | quiet: | latest 3");
}

TEST_CASE("correction: every value of the view loses its stamp") {
    Restart r;
    r.frame({{"act", {4, 5}, {10, 11}}});
    r.frame({{"act", {INT64_MIN, INT64_MIN}, {10, 11}}});
    EXPECT_STATE(r, "act: | quiet: | latest 5");
}

TEST_CASE("correction: the last stamp is corrected down and a value follows") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3, 4}, {10, 11, 12, 13, 14}}, {"quiet", {0, 9}}});
    r.frame({{"act", {0, 1, 2, 3, 1, 2}, {10, 11, 12, 13, 14, 15}}, {"quiet", {0, 9}}});
    EXPECT_STATE(r, "act: 0=10 1=14 2=15 3=13 | quiet: 0=0 9=1 | latest 9");
}

TEST_CASE("made again: a series view begins again with earlier stamps in the next frame") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3, 4}}, {"quiet", {0, 9}}});
    r.frame({{"act", {0, 1, 2}, {20, 21, 22}}, {"quiet", {0, 9}}});
    r.frame({{"act", {0, 1, 2}, {20, 21, 22}}, {"quiet", {0, 9}}});
    EXPECT_STATE(r, "act: 0=20 1=21 2=22 3=3 4=4 | quiet: 0=0 9=1 | latest 9");
}

TEST_CASE("made again: the view has no values for a frame before it begins again") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3, 4}}, {"quiet", {0, 9}}});
    r.frame({{"act", {}}, {"quiet", {0, 9}}});
    r.frame({{"act", {0, 1, 2}, {20, 21, 22}}, {"quiet", {0, 9}}});
    r.frame({{"act", {0, 1, 2}, {20, 21, 22}}, {"quiet", {0, 9}}});
    EXPECT_STATE(r, "act: 0=20 1=21 2=22 3=3 4=4 | quiet: 0=0 9=1 | latest 9");
}

TEST_CASE("made again: the view leaves the listing for a frame before it begins again") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3, 4}}, {"quiet", {0, 9}}});
    r.frame({{"quiet", {0, 9}}});
    r.frame({{"act", {0, 1, 2}, {20, 21, 22}}, {"quiet", {0, 9}}});
    r.frame({{"act", {0, 1, 2}, {20, 21, 22}}, {"quiet", {0, 9}}});
    EXPECT_STATE(r, "act: 0=20 1=21 2=22 3=3 4=4 | quiet: 0=0 9=1 | latest 9");
}

TEST_CASE("first look: the view already holds repeated stamps") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 2, 3}, {0, 1, 2, 3, 4, 5, 20, 30}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 2, 3}, {0, 1, 2, 3, 4, 5, 20, 30}}});
    EXPECT_STATE(r, "act: 0=0 1=1 2=20 3=30 4=4 5=5 | quiet: | latest 5");
}

TEST_CASE("late samples: two samples repeat in a single frame") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 6, 5, 6}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 6, 5, 6}}});
    EXPECT_STATE(r, "act: 0=0 1=1 2=2 3=3 4=4 5=7 6=8 | quiet: | latest 6");
}

TEST_CASE("late samples: a histogram view before the series in the frame goes back first") {
    Restart r;
    r.frame({Restart::histogram("hist", 100), {"act", {99, 100}}});
    r.frame({Restart::histogram("hist", 50), {"act", {99, 100, 51, 52}}});
    r.frame({Restart::histogram("hist", 50), {"act", {99, 100, 51, 52}}});
    EXPECT_STATE(r, "act: 51=2 52=3 99=0 100=1 | quiet: | latest 100");
}

TEST_CASE("correction: a duplicate stamp moves below other kept steps") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3, 4, 5}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 3, 4}, {0, 1, 2, 3, 4, 5, 30, 40}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 3, 1}, {0, 1, 2, 3, 4, 5, 30, 40}}});
    r.frame({{"act", {0, 1, 2, 3, 4, 5, 3, 1}, {0, 1, 2, 3, 4, 5, 30, 40}}});
    EXPECT_STATE(r, "act: 0=0 1=40 2=2 3=30 4=4 5=5 | quiet: | latest 5");
}

TEST_CASE("correction: a stamp moves below a step that left the view") {
    Restart r;
    r.frame({{"act", {0, 1, 2, 3}, {0, 1, 2, 3}, 4}});
    r.frame({{"act", {4, 5, 6, 7}, {4, 5, 6, 7}, 8}});
    r.frame({{"act", {4, 5, 6, 2}, {4, 5, 6, 7}, 8}});
    r.frame({{"act", {4, 5, 6, 2}, {4, 5, 6, 7}, 8}});
    EXPECT_STATE(r, "act: 0=0 1=1 2=7 3=3 4=4 5=5 6=6 | quiet: | latest 7");
}

TEST_CASE("correction: only values without a stamp are rewritten before a late sample") {
    Restart r;
    r.frame({{"act", {10, INT64_MIN, INT64_MIN, INT64_MIN}, {1, 2, 3, 4}, 4}});
    r.frame({{"act", {INT64_MIN, INT64_MIN, INT64_MIN, INT64_MIN}, {2, 9, 4, 5}, 5}});
    r.frame({{"act", {INT64_MIN, INT64_MIN, INT64_MIN, 5}, {9, 4, 5, 6}, 6}});
    EXPECT_STATE(r, "act: 5=6 10=1 | quiet: | latest 10");
}

TEST_CASE("depth applies to distinct steps after all corrections in the first frame") {
    Restart r;
    Restart::Series act{"act", {}, {}};
    for (int i = 0; i < 100; ++i) act.stamps.push_back(i);
    act.stamps.push_back(50);
    act.stamps.push_back(51);
    r.frame({act});
    r.frame({act});
    const auto kept = r.history.window("act", 0, 100);
    REQUIRE(kept.size() == 64);
    CHECK(kept.front().first == 36);
    CHECK(kept.back().first == 99);
    CHECK(r.history.at("act", 50)->second.element(0) == 100);
    CHECK(r.history.at("act", 51)->second.element(0) == 101);
}

TEST_CASE("a full source receives new samples and a late correction in one frame") {
    Restart r;
    Restart::Series act{"act", {}, {}};
    for (int i = 0; i < 100; ++i) act.stamps.push_back(i);
    r.frame({act});
    act.stamps.insert(act.stamps.end(), {100, 101, 90});
    r.frame({act});
    r.frame({act});
    const auto kept = r.history.window("act", 0, 101);
    REQUIRE(kept.size() == 64);
    CHECK(kept.front().first == 38);
    CHECK(kept.back().first == 101);
    CHECK(r.history.at("act", 90)->second.element(0) == 102);
}

TEST_CASE("series history: a gap in the received series") {
    Restart r;
    r.frame({{"act", {0, 10, 20, 30}}});
    r.frame({{"act", {0, 10, 20, 30, INT64_MIN, INT64_MIN, 60, 70}}});
    r.frame({{"act", {0, 10, 20, 30, INT64_MIN, INT64_MIN, 60, 70}}});
    EXPECT_STATE(r, "act: 0=0 10=1 20=2 30=3 60=6 70=7 | quiet: | latest 70");
    const auto entry = r.catalog.describe("live:act");
    REQUIRE(entry.entry);
    REQUIRE(entry.entry->warnings.size() == 1);
    CHECK(entry.entry->warnings.front().find("Step history omits") != std::string::npos);
    CHECK(entry.entry->warnings.front().find("no step stamp") != std::string::npos);
}

TEST_CASE("series history: a late snapshot of another view on the receive thread") {
    Restart r;
    r.history.append_view("live:other", 25, TensorData::allocate(DType::f32, {1}).tensor);
    r.frame({{"act", {0, 10, 20, 30, 40}}});
    r.history.append_view("live:other", 45, TensorData::allocate(DType::f32, {1}).tensor);
    r.history.append_view("live:other", 15, TensorData::allocate(DType::f32, {1}).tensor);
    r.frame({{"act", {0, 10, 20, 30, 40, 50}}});
    r.frame({{"act", {0, 10, 20, 30, 40, 50}}});
    EXPECT_STATE(r, "act: 0=0 10=1 20=2 30=3 40=4 50=5 | quiet: | latest 50");
    const auto entry = r.catalog.describe("live:act");
    REQUIRE(entry.entry);
    CHECK(entry.entry->warnings.empty());
}

TEST_CASE("series history: an evaluation reply at an older step") {
    Restart r;
    const auto parsed = blueprint::parse_toml(
        "caliper_blueprint = 4\n[[source]]\nid = 'act'\ncatalog = 'live:act'\nhistory = 65536\n"
        "[[source]]\nid = 'reply'\ncatalog = 'live:eval.reply.scan'\nhistory = 0\n");
    REQUIRE(parsed.ok());
    r.history.configure(parsed.blueprint);
    r.frame({{"act", {1270, 1280, 1290, 1300, 1310}}});
    r.history.append_view("live:eval.reply.scan", 1300, TensorData::allocate(DType::f32, {4}).tensor);
    r.frame({{"act", {1270, 1280, 1290, 1300, 1310, 1320, 1330}}});
    r.history.append_view("live:eval.reply.scan", 1295, TensorData::allocate(DType::f32, {4}).tensor);
    r.frame({{"act", {1270, 1280, 1290, 1300, 1310, 1320, 1330, 1340}}});
    r.frame({{"act", {1270, 1280, 1290, 1300, 1310, 1320, 1330, 1340}}});
    EXPECT_STATE(r, "act: 1270=0 1280=1 1290=2 1300=3 1310=4 1320=5 1330=6 1340=7 | quiet: | latest 1340");
}
