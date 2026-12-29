// The checks of a view entry and of its segment header, on plain memory without a session.
#include "live_fixture.h"

#include "compute/live/live_view_segment_check.h"

using namespace live_test;

namespace {

constexpr int32_t kProducer = 41;

// The row of the table and the header of the segment that a producer writes for one stream.
struct Written {
    StreamEntry entry{};
    CaliperLiveSegmentHeader header{};

    Written(uint32_t kind, int32_t dtype, std::vector<int64_t> shape, int64_t aux_count = 0, uint64_t stream = 9) {
        uint64_t bytes = dtype_bytes(dtype);
        for (const int64_t n : shape) bytes *= (uint64_t)n;
        const Layout l = make_layout(bytes, (uint64_t)aux_count * sizeof(float), kind_slots(kind));
        entry = {sizeof entry, CALIPER_LIVE_ENTRY_ACTIVE, kind, dtype, (uint32_t)shape.size(), l.slot_count, {}, stream,
                 l.payload_bytes, l.stats_bytes, l.segment_bytes, {}, l.aux_bytes, aux_count};
        std::copy(shape.begin(), shape.end(), entry.shape);
        header = {CALIPER_LIVE_SEG_MAGIC, CALIPER_LIVE_PROTOCOL_VERSION, sizeof header, kProducer, l.slot_count, stream,
                  l.payload_bytes, l.stats_bytes, l.segment_bytes};
        header.kind = kind;
        header.aux_bytes = l.aux_bytes;
        std::copy_n(l.slot_offset, CALIPER_LIVE_SLOTS, header.slot_offset);
        std::copy_n(l.aux_offset, CALIPER_LIVE_SLOTS, header.aux_offset);
        std::copy_n(l.stats_offset, CALIPER_LIVE_SLOTS, header.stats_offset);
    }
    bool segment_ok(Layout* checked) const { return view_segment_ok(&header, entry, kProducer, checked); }
};

Written point_view() { return {CALIPER_LIVE_KIND_POINTS, CALIPER_DT_F32, {5, 3}, 5}; }

}  // namespace

TEST_CASE("live/posix: the entry check accepts each kind only with its type and shape") {
    CHECK(view_entry_ok(point_view().entry));
    CHECK(view_entry_ok(Written(CALIPER_LIVE_KIND_HEATMAP, CALIPER_DT_F32, {4, 6}).entry));
    CHECK(view_entry_ok(Written(CALIPER_LIVE_KIND_IMAGE, CALIPER_DT_U8, {4, 6, 4}).entry));
    CHECK(view_entry_ok(Written(CALIPER_LIVE_KIND_SERIES, CALIPER_DT_F32, {8}).entry));
    CHECK(view_entry_ok(Written(CALIPER_LIVE_KIND_HISTOGRAM, CALIPER_DT_F32, {8}).entry));
    CHECK_FALSE(view_entry_ok(Written(CALIPER_LIVE_KIND_HEATMAP, CALIPER_DT_U8, {4, 6}).entry));
    CHECK_FALSE(view_entry_ok(Written(CALIPER_LIVE_KIND_IMAGE, CALIPER_DT_U8, {4, 6, 3}).entry));
    CHECK_FALSE(view_entry_ok(Written(CALIPER_LIVE_KIND_SERIES, CALIPER_DT_F32, {2, 4}).entry));
    CHECK_FALSE(view_entry_ok(Written(CALIPER_LIVE_KIND_HEATMAP, CALIPER_DT_F32, {4, 6}, 4).entry));
    CHECK_FALSE(view_entry_ok(Written(CALIPER_LIVE_KIND_POINTS, CALIPER_DT_F32, {5, 3}, 4).entry));
}

TEST_CASE("live/posix: the entry check refuses sizes that do not agree") {
    auto view = point_view();
    SUBCASE("no stream") { view = Written(CALIPER_LIVE_KIND_POINTS, CALIPER_DT_F32, {5, 3}, 5, 0); }
    SUBCASE("a short entry") { --view.entry.struct_size; }
    SUBCASE("the slots of another kind") { view.entry.slot_count = 1; }
    SUBCASE("a payload of another size") { view.entry.slot_bytes += 4; }
    SUBCASE("an empty axis") { view.entry.shape[0] = view.entry.aux_count = 0; }
    SUBCASE("a segment that ends inside a page") { view.entry.segment_bytes += 8; }
    CHECK_FALSE(view_entry_ok(view.entry));
}

TEST_CASE("live/posix: the segment check gives the layout of the header only for the entry and its producer") {
    auto view = point_view();
    Layout layout;
    REQUIRE(view.segment_ok(&layout));
    CHECK(layout.slot_count == CALIPER_LIVE_SLOTS);
    CHECK(layout.segment_bytes == view.entry.segment_bytes);
    CHECK(layout.payload_bytes == view.entry.slot_bytes);
    CHECK(layout.stats_bytes == view.entry.stats_bytes);
    for (int i = 0; i < CALIPER_LIVE_SLOTS; ++i) {
        CHECK(layout.slot_offset[i] == view.header.slot_offset[i]);
        CHECK(layout.aux_offset[i] == view.header.aux_offset[i]);
        CHECK(layout.stats_offset[i] == view.header.stats_offset[i]);
    }
    Layout unused;
    unused.segment_bytes = 1;
    SUBCASE("another producer") { view.header.writer_pid = kProducer + 1; }
    SUBCASE("another stream") { view.header = Written(CALIPER_LIVE_KIND_POINTS, CALIPER_DT_F32, {5, 3}, 5, 10).header; }
    SUBCASE("another kind") { view.header.kind = CALIPER_LIVE_KIND_HEATMAP; }
    SUBCASE("another protocol version") { ++view.header.version; }
    SUBCASE("a payload that overlaps the next slot") { view.header.slot_offset[0] = view.header.slot_offset[1]; }
    CHECK_FALSE(view.segment_ok(&unused));
    CHECK(unused.segment_bytes == 1);
}
