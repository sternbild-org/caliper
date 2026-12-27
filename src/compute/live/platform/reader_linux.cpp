#include "compute/live/shared_source.h"
#include "compute/live/stream_slot.h"

namespace caliper_live {
namespace {

// The claim of one pending stream read, on the view mapping that it reads. The
// reader moves a claim only forward, from the reading word to the previous
// word, so the claim clears the word that still holds its slot.
struct Claim {
    std::shared_ptr<Admission> admission;
    std::shared_ptr<void> mapping;
    uint32_t slot;

    ~Claim() {
        if (!admission->held()) return;
        auto* h = static_cast<CaliperLiveSegmentHeader*>(mapping.get());
        if (load_seqcst(&h->viewer_reading_slot) == slot)
            store_seqcst(&h->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
        else if (load_seqcst(&h->viewer_prev_slot) == slot)
            store_seqcst(&h->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
    }
};

class StreamSource final : public ShmSource {
public:
    // The control, view table and CPU series must be readable without a GPU, so the host
    // adapter maps them. The stream adapter checks the caller's device when a read starts.
    StreamSource(std::unique_ptr<SessionConnection> connection, std::shared_ptr<void> control,
                 caliper::device::DeviceAdapter& streams)
        : ShmSource(std::move(connection), std::move(control), *caliper::device::find(CALIPER_DEV_CPU), {}, true),
          streams_(streams) {}

    std::unique_ptr<Read> read_slot(uint64_t key, uint64_t after, void* stream,
                                    const StreamSubmit& submit, std::string* error) override {
        std::string reason;
        auto& message = error ? *error : reason;
        message.clear();
        if (!stream || !submit) {
            message = "A shared read requires an ordered stream and a callback.";
            return {};
        }
        StreamSlot slot;
        auto claim = claim_slot(key, after, &slot, &message);
        if (!claim) return {};
        // Publication already proves the write. The completion event protects
        // both the slot and the connection, even after the source closes.
        caliper::device::Segment segment{};
        segment.memory = slot.snapshot.memory;
        segment.memory.owner = std::move(claim);
        segment.data = segment.host_pointer = segment.memory.handle;
        segment.bytes = slot.segment_bytes;
        return streams_.read(segment, {{}, stream, [&](const auto& input, void* queue) {
            slot.device = input.index;
            return submit(slot, queue);
        }, [admission = admission_] { return admission->held(); }}, message);
    }

private:
    std::unique_ptr<Claim> claim_slot(uint64_t key, uint64_t after_seq, StreamSlot* out, std::string* error) {
        auto fail = [&](const char* reason) -> std::unique_ptr<Claim> {
            if (error) *error = reason;
            return {};
        };
        Mapped* m = find(key);
        if (!m || m->layout.slot_count == 1) return fail("This view cannot supply a stream slot.");
        if (!admitted()) return fail("The stream source lost its connection.");
        auto* h = m->hdr;
        const uint32_t s = load_seqcst(&h->published_slot);
        const uint32_t old = load_seqcst(&h->viewer_reading_slot);
        const uint32_t prev = load_seqcst(&h->viewer_prev_slot);
        if (s == CALIPER_LIVE_SLOT_NONE) return {};
        if (s >= m->layout.slot_count) return fail("Invalid published stream slot.");
        // A held slot has stable metadata. A poll of the current frame needs
        // no new claim, even while its predecessor is still on display.
        const bool held = s == old || s == prev;
        if (held && h->slot[s].seq <= after_seq) return {};
        if (old != CALIPER_LIVE_SLOT_NONE && prev != CALIPER_LIVE_SLOT_NONE)
            return fail(caliper_live::kClaimsBusy);
        if (held) return fail("The published stream slot already has a reader claim.");

        std::unique_ptr<Claim> claim(new Claim{admission_, m->mapping, s});
        // Writers load reading before previous. Never reverse this transfer,
        // even when a concurrent publish invalidates the provisional claim.
        if (old != CALIPER_LIVE_SLOT_NONE) store_seqcst(&h->viewer_prev_slot, old);
        store_seqcst(&h->viewer_reading_slot, s);
        if (load_seqcst(&h->published_slot) != s) return {};  // Lost the publication race. Retry next poll.
        const CaliperLiveSlotMeta meta = h->slot[s];
        if (m->kind == CALIPER_LIVE_KIND_POINTS &&
            ((meta.points_dims != 2 && meta.points_dims != 3) || meta.label_count < 0 ||
             (meta.label_count && !m->aux_count))) return fail("Invalid stream point metadata.");
        if (meta.stats_count < 0 || (uint64_t)meta.stats_count > m->layout.stats_bytes / sizeof(float))
            return fail("Invalid stream slot statistics.");
        if (meta.seq <= after_seq) return {};

        // header_ok checked all regions together against the backed mapping.
        // Only the claimed metadata can narrow the meaningful stats extent.
        out->key = key;
        fill(*m, s, meta, &out->snapshot);
        const auto& snap = out->snapshot;
        const auto* base = static_cast<const uint8_t*>(snap.host_base);
        out->segment_bytes = m->layout.segment_bytes;
        out->payload = {base + snap.byte_offset, m->layout.payload_bytes};
        if (snap.aux_count) out->aux = {base + snap.aux_offset, (size_t)snap.aux_count * sizeof(float)};
        out->stats = {snap.stats, (size_t)snap.stats_count * sizeof(float)};
        return claim;
    }

    caliper::device::DeviceAdapter& streams_;
};

}  // namespace

std::unique_ptr<Source> open_stream_source(std::unique_ptr<SessionConnection> connection, std::string* error) {
    auto* streams = caliper::device::select(caliper::device::Export::Stream, *error);
    if (!streams) return {};
    auto control = map_control(*connection, error);
    if (!control) return {};
    return std::make_unique<StreamSource>(std::move(connection), std::move(control), *streams);
}

}  // namespace caliper_live
