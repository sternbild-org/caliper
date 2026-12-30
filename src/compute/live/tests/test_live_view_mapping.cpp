// One mapped view without a source. The header of its segment shows the words that the viewer writes.
#include "live_fixture.h"

#include "compute/live/live_view_mapping.h"
#include "compute/live/shared_source.h"
#include "compute/live/stream_slot.h"

using namespace live_test;

namespace {

// The producer process adds a view of points and then a series, and it counts its streams from 1.
constexpr uint64_t kPoints = 1, kSeries = 2;

// One view of the producer process, which the admitted viewer of this process has mapped.
struct MappedView {
    Session test;
    Producer producer{test};
    std::unique_ptr<ReaderControl> control;
    ViewMapping view;

    explicit MappedView(uint64_t stream) {
        producer.expect_reply();
        std::string error;
        auto connection = caliper_test::connect(test.root, test.token, &error);
        REQUIRE_MESSAGE(connection, error);
        auto memory = map_control(*connection, &error);
        REQUIRE_MESSAGE(memory, error);
        control = std::make_unique<ReaderControl>(std::move(connection), std::move(memory), nullptr);
        uint64_t seen = UINT64_MAX;
        std::vector<StreamEntry> table;
        REQUIRE(control->read_table(&seen, &table));
        control->connection().request(stream);
        caliper_test::wait_for_producer(control->connection().descriptor());
        bool opened = false;
        control->connection().receive([&](uint64_t id, int file, const std::string&) {
            opened = id == stream && view.open(table[stream - 1], file, producer.pid,
                                               *caliper::device::find(CALIPER_DEV_CPU), nullptr);
        });
        REQUIRE(opened);
        CHECK(view.key() == stream);
    }
    // The producer publishes the value 22 after it reads the heartbeat of this viewer.
    void publish_next() {
        control->heartbeat();
        producer.send('p');
        producer.expect_reply();
    }
};

CaliperLiveSegmentHeader* header_of(const Snapshot& snapshot) {
    return static_cast<CaliperLiveSegmentHeader*>(snapshot.host_base);
}

}  // namespace

TEST_CASE("live/posix: a view mapping claims the newest snapshot and keeps the one before it") {
    MappedView at(kPoints);
    CHECK(at.view.name() == "points");
    Snapshot first, second, third;
    REQUIRE(at.view.take(0, &first));
    const auto* header = header_of(first);
    CHECK(*region(first.host_base, first.byte_offset) == 11);
    CHECK(load_seqcst(&header->viewer_reading_slot) == first.slot);
    CHECK(load_seqcst(&header->viewer_prev_slot) == CALIPER_LIVE_SLOT_NONE);
    CHECK_FALSE(at.view.take(first.seq, &second));

    at.publish_next();
    REQUIRE(at.view.take(first.seq, &second));
    CHECK(*region(second.host_base, second.byte_offset) == 22);
    CHECK(load_seqcst(&header->viewer_reading_slot) == second.slot);
    CHECK(load_seqcst(&header->viewer_prev_slot) == first.slot);
    at.view.release_prev();
    CHECK(load_seqcst(&header->viewer_prev_slot) == CALIPER_LIVE_SLOT_NONE);

    at.publish_next();
    REQUIRE(at.view.take(second.seq, &third));
    CHECK(third.slot != second.slot);
    at.view.unclaim();   // the view still shows the second snapshot
    CHECK(load_seqcst(&header->viewer_reading_slot) == second.slot);
    at.view.release_claims();
    CHECK(load_seqcst(&header->viewer_reading_slot) == CALIPER_LIVE_SLOT_NONE);
    CHECK(load_seqcst(&header->viewer_prev_slot) == CALIPER_LIVE_SLOT_NONE);
}

TEST_CASE("live/posix: a view mapping counts the draws and reads the drops of the producer") {
    MappedView at(kPoints);
    Snapshot snapshot;
    REQUIRE(at.view.take(0, &snapshot));
    auto* header = header_of(snapshot);
    at.view.drew(snapshot.seq, 0);
    CHECK(load_acquire(&header->viewer_seq) == snapshot.seq);
    CHECK(load_acquire(&header->skipped_viewer) == 0);
    at.view.drew(snapshot.seq + 3, 2);
    CHECK(load_acquire(&header->viewer_seq) == snapshot.seq + 3);
    CHECK(load_acquire(&header->skipped_viewer) == 2);
    CHECK(at.view.producer_dropped() == 0);
    fetch_add(&header->dropped_client, (uint64_t)1);   // the word that the producer counts
    CHECK(at.view.producer_dropped() == 1);
}

TEST_CASE("live/posix: a series is read without a claim") {
    MappedView at(kSeries);
    REQUIRE(at.view.one_slot());
    Snapshot snapshot;
    REQUIRE(at.view.take(0, &snapshot));
    CHECK(snapshot.series_total == 4);
    CHECK(*region(snapshot.host_base, snapshot.byte_offset) == 3);
    at.view.release_prev();
    at.view.unclaim();
    CHECK(load_seqcst(&header_of(snapshot)->viewer_reading_slot) == CALIPER_LIVE_SLOT_NONE);
    CHECK(load_seqcst(&header_of(snapshot)->viewer_prev_slot) == CALIPER_LIVE_SLOT_NONE);
}

TEST_CASE("live/posix: each stream claim clears only its own slot") {
    MappedView at(kPoints);
    std::shared_ptr<Admission> admission = at.control->admission();
    StreamSlot slot;
    std::string error;
    auto first = at.view.claim_stream(admission, 0, &slot, &error);
    REQUIRE_MESSAGE(first, error);
    const Snapshot held = slot.snapshot;   // it keeps the mapping for the last checks
    const auto* header = header_of(held);
    CHECK(slot.key == kPoints);
    CHECK(slot.payload.bytes == 2 * 3 * sizeof(float));
    CHECK(*static_cast<const float*>(slot.payload.data) == 11);
    CHECK(*static_cast<const float*>(slot.aux.data) == 12);
    CHECK(load_seqcst(&header->viewer_reading_slot) == first->slot);
    CHECK_FALSE(at.view.claim_stream(admission, held.seq, &slot, &error));
    CHECK(error.empty());   // no newer snapshot

    at.publish_next();
    auto second = at.view.claim_stream(admission, held.seq, &slot, &error);
    REQUIRE_MESSAGE(second, error);
    CHECK(load_seqcst(&header->viewer_prev_slot) == first->slot);
    CHECK(load_seqcst(&header->viewer_reading_slot) == second->slot);
    at.publish_next();
    CHECK_FALSE(at.view.claim_stream(admission, slot.snapshot.seq, &slot, &error));
    CHECK(error == kClaimsBusy);

    first.reset();
    CHECK(load_seqcst(&header->viewer_prev_slot) == CALIPER_LIVE_SLOT_NONE);
    CHECK(load_seqcst(&header->viewer_reading_slot) == second->slot);
    // The claim keeps the admission after the view and the control of its session.
    at.view = ViewMapping();
    at.control.reset();
    std::weak_ptr<Admission> last = std::exchange(admission, nullptr);
    REQUIRE(last.lock());
    CHECK(load_seqcst(&header->viewer_reading_slot) == second->slot);
    second.reset();
    CHECK(load_seqcst(&header->viewer_reading_slot) == CALIPER_LIVE_SLOT_NONE);
    CHECK(last.expired());
}
