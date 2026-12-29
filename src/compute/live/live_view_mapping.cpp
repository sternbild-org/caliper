#include "compute/live/live_view_mapping.h"

#include "caliper/live_net.h"
#include "compute/live/live_view_segment_check.h"
#include "compute/live/stream_slot.h"

#include <algorithm>
#include <utility>

namespace caliper_live {

StreamClaim::~StreamClaim() {
    if (!admission->held()) return;
    auto* h = static_cast<CaliperLiveSegmentHeader*>(mapping.get());
    if (load_seqcst(&h->viewer_reading_slot) == slot)
        store_seqcst(&h->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
    else if (load_seqcst(&h->viewer_prev_slot) == slot)
        store_seqcst(&h->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
}

bool ViewMapping::open(const StreamEntry& e, int fd, int32_t producer, caliper::device::DeviceAdapter& adapter,
                       void* device) {
    if (!view_entry_ok(e)) return false;
    std::string reason;
    caliper::device::SegmentFile file{fd};
    auto buffer = adapter.open_segment({{}, e.segment_bytes, 0, &file, device}, reason);
    if (!buffer) return false;
    memory_ = std::move(buffer->memory);
    memory_.read_only = true;
    mapping_ = {memory_.owner, buffer->host_pointer};
    device_ = memory_.kind == caliper::device::ExternalKind::HostMemory ? CALIPER_DEV_CPU : adapter.kind();
    auto* h = static_cast<CaliperLiveSegmentHeader*>(mapping_.get());
    if (!view_segment_ok(h, e, producer, &layout_)) return false;
    key_ = e.view_id;
    name_ = e.name;
    kind_ = e.kind;
    dtype_ = e.dtype;
    ndim_ = (int32_t)e.ndim;
    for (int i = 0; i < 4; ++i) shape_[i] = e.shape[i];
    aux_count_ = e.aux_count;
    hdr_ = h;
    return true;
}

// A series has no slot claim. Copy both arrays between matching revisions. A concurrent
// publish invalidates the copy, but the earlier cut must still reach the next take.
bool ViewMapping::take_series(uint64_t seq, uint64_t after_seq, Snapshot* out) {
    auto* h = reinterpret_cast<CaliperLiveSeriesHeader*>(hdr_);
    if (seq <= after_seq || load_acquire(&h->revision) != seq) return false;
    const uint64_t capacity = layout_.payload_bytes / sizeof(float);
    const uint64_t first = load_acquire(&h->first);
    const uint64_t count = load_acquire(&h->count);
    if (!count || count > capacity || first >= capacity) return false;
    const auto* steps = reinterpret_cast<const int64_t*>(static_cast<uint8_t*>(mapping_.get()) + layout_.series_offset);
    const auto* values = reinterpret_cast<const float*>(steps + capacity);
    struct Copy {
        std::vector<int64_t> steps;
        std::vector<float> values;
    };
    auto copy = std::make_shared<Copy>();
    const auto pending = __atomic_exchange_n(&h->pending_cut, INT64_MAX, __ATOMIC_ACQ_REL);
    int64_t cut = after_seq ? pending : load_acquire(&h->first_cut);
    if (after_seq < series_seq_) cut = std::min(cut, series_cut_);  // previous take was not adopted
    bool valid = cut >= 0;
    int64_t previous = -1;
    for (uint64_t i = 0; i < count; ++i) {
        const auto pos = (first + i) % capacity;
        const int64_t step = load_acquire(&steps[pos]);
        if (step <= previous) {
            valid = false;
            break;
        }
        previous = step;
        if (step < cut) continue;
        float value;
        __atomic_load(&values[pos], &value, __ATOMIC_ACQUIRE);
        copy->steps.push_back(step);
        copy->values.push_back(value);
    }
    const uint64_t stamp = load_acquire(&hdr_->stamp_ns);
    if (!valid || copy->steps.empty() || load_seqcst(&h->revision) != seq) {
        retain_series_cut(&h->pending_cut, pending);
        return false;
    }
    series_seq_ = seq;
    series_cut_ = cut;
    *out = Snapshot{};
    out->borrow_host(copy->values.data(), copy->values.size() * sizeof(float));
    out->kind = kind_;
    out->dtype = dtype_;
    out->ndim = 1;
    out->shape[0] = out->series_total = copy->steps.size();
    out->series_axis = {copy->steps.data(), cut};
    out->seq = seq;
    out->stamp_ns = stamp;
    out->copied_bytes = copy->steps.size() * (sizeof(int64_t) + sizeof(float));
    out->memory.owner = std::move(copy);
    return true;
}

bool ViewMapping::take(uint64_t after_seq, Snapshot* out) {
    CaliperLiveSegmentHeader* h = hdr_;
    uint64_t seq = load_acquire(&h->seq);
    if (seq == 0 || seq == after_seq) return false;
    if (layout_.series_offset) return take_series(seq, after_seq, out);

    if (layout_.slot_count == 1) {
        // SERIES: one never-claimed slot. Read its meta between two equal
        // seq loads (the client rewrites it on every publish).
        CaliperLiveSlotMeta meta{};
        bool ok = false;
        for (int tries = 0; tries < 4 && !ok; ++tries) {
            meta = h->slot[0];
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            const uint64_t again = load_acquire(&h->seq);
            ok = again == seq && meta.seq == seq;
            seq = again;
        }
        if (!ok || meta.seq <= after_seq) return false;
        fill(0, meta, out);
        return true;
    }

    // Keep protecting what the view shows (a points view draws its payload
    // every frame) while claiming the newest: prev first, then the claim
    // (the viewer half of the Dekker pair in live.h).
    const uint32_t old = cur_;
    store_seqcst(&h->viewer_prev_slot, old);
    prev_ = old;
    uint32_t s = CALIPER_LIVE_SLOT_NONE;
    for (int tries = 0; tries < 8; ++tries) {
        const uint32_t p = load_seqcst(&h->published_slot);
        if (p >= layout_.slot_count) break;
        store_seqcst(&h->viewer_reading_slot, p);
        if (load_seqcst(&h->published_slot) == p) { s = p; break; }
    }
    if (s == CALIPER_LIVE_SLOT_NONE) {   // client is publishing fast; next frame
        restore();
        return false;
    }
    const CaliperLiveSlotMeta meta = h->slot[s];
    if (meta.seq <= after_seq) {
        restore();
        return false;
    }
    if (kind_ == CALIPER_LIVE_KIND_AUDIO &&
        (meta.sample_rate < CALIPER_NET_AUDIO_MIN_RATE_HZ ||
         meta.sample_rate > CALIPER_NET_AUDIO_MAX_RATE_HZ)) {
        restore();
        return false;
    }
    cur_ = s;
    fill(s, meta, out);
    return true;
}

void ViewMapping::release_prev() {
    if (prev_ == CALIPER_LIVE_SLOT_NONE) return;
    store_seqcst(&hdr_->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
    prev_ = CALIPER_LIVE_SLOT_NONE;
}

void ViewMapping::unclaim() {
    if (layout_.slot_count == 1) return;
    restore();
}

void ViewMapping::release_claims() {
    store_seqcst(&hdr_->viewer_prev_slot, CALIPER_LIVE_SLOT_NONE);
    store_seqcst(&hdr_->viewer_reading_slot, CALIPER_LIVE_SLOT_NONE);
}

void ViewMapping::drew(uint64_t seq, uint64_t skipped) {
    store_release(&hdr_->viewer_seq, seq);
    if (skipped) fetch_add(&hdr_->skipped_viewer, skipped);
}

std::unique_ptr<StreamClaim> ViewMapping::claim_stream(const std::shared_ptr<Admission>& admission, uint64_t after_seq,
                                                       StreamSlot* out, std::string* error) {
    auto fail = [&](const char* reason) -> std::unique_ptr<StreamClaim> {
        if (error) *error = reason;
        return {};
    };
    auto* h = hdr_;
    const uint32_t s = load_seqcst(&h->published_slot);
    const uint32_t old = load_seqcst(&h->viewer_reading_slot);
    const uint32_t prev = load_seqcst(&h->viewer_prev_slot);
    if (s == CALIPER_LIVE_SLOT_NONE) return {};
    if (s >= layout_.slot_count) return fail("Invalid published stream slot.");
    // A held slot has stable metadata. A poll of the current frame needs
    // no new claim, even while its predecessor is still on display.
    const bool held = s == old || s == prev;
    if (held && h->slot[s].seq <= after_seq) return {};
    if (old != CALIPER_LIVE_SLOT_NONE && prev != CALIPER_LIVE_SLOT_NONE)
        return fail(caliper_live::kClaimsBusy);
    if (held) return fail("The published stream slot already has a reader claim.");

    std::unique_ptr<StreamClaim> claim(new StreamClaim{admission, mapping_, s});
    // Writers load reading before previous. Never reverse this transfer,
    // even when a concurrent publish invalidates the provisional claim.
    if (old != CALIPER_LIVE_SLOT_NONE) store_seqcst(&h->viewer_prev_slot, old);
    store_seqcst(&h->viewer_reading_slot, s);
    if (load_seqcst(&h->published_slot) != s) return {};  // Lost the publication race. Retry next poll.
    const CaliperLiveSlotMeta meta = h->slot[s];
    if (kind_ == CALIPER_LIVE_KIND_POINTS &&
        ((meta.points_dims != 2 && meta.points_dims != 3) || meta.label_count < 0 ||
         (meta.label_count && !aux_count_))) return fail("Invalid stream point metadata.");
    if (meta.stats_count < 0 || (uint64_t)meta.stats_count > layout_.stats_bytes / sizeof(float))
        return fail("Invalid stream slot statistics.");
    if (meta.seq <= after_seq) return {};

    // header_ok checked all regions together against the backed mapping.
    // Only the claimed metadata can narrow the meaningful stats extent.
    out->key = key_;
    fill(s, meta, &out->snapshot);
    const auto& snap = out->snapshot;
    const auto* base = static_cast<const uint8_t*>(snap.host_base);
    out->segment_bytes = layout_.segment_bytes;
    out->payload = {base + snap.byte_offset, layout_.payload_bytes};
    if (snap.aux_count) out->aux = {base + snap.aux_offset, (size_t)snap.aux_count * sizeof(float)};
    out->stats = {snap.stats, (size_t)snap.stats_count * sizeof(float)};
    return claim;
}

void ViewMapping::restore() {
    store_seqcst(&hdr_->viewer_reading_slot, prev_);
    cur_ = prev_;
}

void ViewMapping::fill(uint32_t s, const CaliperLiveSlotMeta& meta, Snapshot* out) const {
    out->memory = memory_;
    out->device = device_;
    out->device_index = 0;  // local mappings use the session device
    out->host_base = mapping_.get();
    out->byte_offset = layout_.slot_offset[s];
    out->aux_offset = aux_count_ ? layout_.aux_offset[s] : 0;
    out->aux_count = aux_count_;
    out->kind = kind_;
    out->dtype = dtype_;
    out->ndim = ndim_;
    for (int i = 0; i < 4; ++i) out->shape[i] = shape_[i];
    out->colormap = meta.colormap;
    out->flags = meta.flags;
    out->vmin = meta.vmin;
    out->vmax = meta.vmax;
    // Written by the client's GPU work (aminmax, bbox, histogram range);
    // complete because the client publishes only after its event completed.
    out->stats = (const float*)((const uint8_t*)mapping_.get() + layout_.stats_offset[s]);
    const int32_t cap = (int32_t)(layout_.stats_bytes / sizeof(float));
    out->stats_count = std::max(0, std::min(meta.stats_count > 0 ? meta.stats_count : 2, cap));
    out->series_total = meta.series_total;
    out->series_axis = {};
    out->points_dims = meta.points_dims;
    out->label_count = meta.label_count;
    out->slot = s;
    out->seq = meta.seq;
    out->stamp_ns = meta.stamp_ns;
    out->sample_rate = (kind_ == CALIPER_LIVE_KIND_AUDIO) ? meta.sample_rate : 0u;
}

}  // namespace caliper_live
