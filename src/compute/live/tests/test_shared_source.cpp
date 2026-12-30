// The source of a viewer on the host adapter, thus without a graphics device in the viewer.
#include "live_fixture.h"

#include "compute/live/shared_source.h"

using namespace live_test;

namespace {

// A source on the session of the producer process, which has a view of points and a series.
// `stream`: the mode of a source that supplies its snapshots through read_slot().
struct Reading {
    Session test;
    Producer producer{test};
    Viewer viewer;

    explicit Reading(bool stream = false) {
        producer.expect_reply();
        std::string error;
        auto* host = caliper::device::find(CALIPER_DEV_CPU);
        viewer = caliper_test::attach(test.root, test.token, &error, [&](auto connection, std::string* why) {
            auto control = map_control(*connection, why);
            REQUIRE_MESSAGE(control, *why);
            return std::make_unique<ShmSource>(std::move(connection), std::move(control), *host, nullptr,
                                               stream ? host : nullptr);
        });
        REQUIRE_MESSAGE(viewer, error);
        REQUIRE(viewer.view("points"));
        REQUIRE(viewer.view("series"));
        REQUIRE(viewer.views.size() == 2);
    }
    uint64_t key(const char* name) { return viewer.view(name)->key; }
    void send(char command) {
        producer.send(command);
        producer.expect_reply();
    }
};

}  // namespace

TEST_CASE("live/posix: a source follows the table of its producer") {
    Reading at;
    CHECK_FALSE(at.viewer->sync(&at.viewer.views));   // nothing changed
    const uint64_t key = at.key("points");
    Snapshot snapshot, next;
    REQUIRE(at.viewer->take(key, 0, &snapshot));
    at.viewer->heartbeat();
    at.send('p');   // the producer has read the heartbeat
    at.send('r');   // another view takes the place of the first one
    REQUIRE(at.viewer->sync(&at.viewer.views));
    REQUIRE(at.viewer.views.size() == 1);
    CHECK(at.viewer.views[0].name == "series");
    CHECK_FALSE(at.viewer->take(key, 0, &next));
    CHECK(*region(snapshot.host_base, snapshot.byte_offset) == 11);   // the snapshot keeps its pages

    REQUIRE(at.viewer.view("points"));
    CHECK(at.key("points") != key);
    REQUIRE(at.viewer->take(at.key("points"), 0, &next));
    CHECK(*region(next.host_base, next.byte_offset) == 33);
}

TEST_CASE("live/posix: the end of a source frees the slots that it holds") {
    Reading at;
    const uint64_t key = at.key("points");
    Snapshot first, second;
    REQUIRE(at.viewer->take(key, 0, &first));
    at.viewer->heartbeat();
    at.send('p');
    REQUIRE(at.viewer->take(key, first.seq, &second));
    const auto* header = static_cast<const CaliperLiveSegmentHeader*>(first.host_base);
    CHECK(load_seqcst(&header->viewer_reading_slot) == second.slot);
    CHECK(load_seqcst(&header->viewer_prev_slot) == first.slot);
    at.viewer.reset();
    CHECK(load_seqcst(&header->viewer_reading_slot) == CALIPER_LIVE_SLOT_NONE);
    CHECK(load_seqcst(&header->viewer_prev_slot) == CALIPER_LIVE_SLOT_NONE);
}

TEST_CASE("live/posix: a source for stream reads takes only a series itself") {
    Reading at(true);
    Snapshot snapshot;
    CHECK_FALSE(at.viewer->take(at.key("points"), 0, &snapshot));
    REQUIRE(at.viewer->take(at.key("series"), 0, &snapshot));
    CHECK(*region(snapshot.host_base, snapshot.byte_offset) == 3);
    std::string error;
    CHECK_FALSE(at.viewer->read_slot(at.key("points"), 0, nullptr, {}, &error));   // the base source has no stream reads
    CHECK(error == "This source has no shared slots.");
}
