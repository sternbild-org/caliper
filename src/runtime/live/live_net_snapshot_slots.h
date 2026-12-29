// Store snapshots for one view and protect both frame claims at publication.
// A failed allocation leaves the last publication available.
#pragma once

#include "compute/live/live_source.h"
#include "protocol/net/wire.h"
#include "runtime/live/live_net_buffer.h"
#include "runtime/live/live_net_source.h"

#include <cstdint>
#include <optional>

namespace caliper_live {

// The receiver fills a free slot outside the source lock. The frame thread
// claims a published slot and can restore its previous claim.
class NetSnapshotSlots {
    // What a slot holds (written by the network thread before it publishes).
    struct SlotMeta {
        uint32_t kind = 0;
        int32_t  dtype = 0;
        int32_t  ndim = 0;
        int64_t  shape[4] = {};
        int32_t  colormap = 0;
        uint32_t flags = 0;
        float    vmin = 0.0f, vmax = 1.0f;
        int32_t  stats_count = 0;
        int32_t  points_dims = 0;
        int32_t  label_count = 0;
        int64_t  aux_count = 0;
        uint64_t aux_offset = 0;
        uint64_t stats_offset = 0;
        uint64_t seq = 0;        // the local publish counter
        uint64_t stamp_ns = 0;
        int64_t  step = INT64_MIN;   // the step stamp; INT64_MIN when none
        uint32_t sample_rate = 0;    // audio sample rate in Hz, 0 for non-audio
        uint64_t copied = 0;     // bytes received into the slot (Snapshot::copied_bytes)
    };

public:
    struct Layout {
        SlotMeta meta;
        uint64_t payload;
        uint64_t aux_bytes;
    };

    // Network thread only.
    static Layout layout(const caliper_net::wire::Snapshot& s, uint32_t kind, bool timelines_listed);
    bool write(uint32_t index, const Layout& layout, const caliper_net::wire::Snapshot& s,
               const NetDevice& device, uint64_t& cap);
    void describe(uint32_t index, const Layout& layout, Snapshot& snapshot) const;
    void show(const caliper_net::wire::Snapshot& s);
    void describe_event(caliper_net::wire::Event& e, uint32_t sub, bool selection, uint32_t kind,
                        const caliper_net::Json& offer) const;
    void reset_producer() { last_producer_seq = 0; }

    // The caller holds the source lock for these operations.
    uint32_t free_slot() const;
    void publish(uint32_t index, const Layout& layout, uint64_t producer_seq, uint64_t seq);
    bool take(uint64_t after_seq, Snapshot* out);
    void release_prev() { prev = CALIPER_LIVE_SLOT_NONE; }
    void unclaim() {
        reading = prev;
        release_prev();
    }
    void lose(SnapshotLoss loss) { loss_ = loss; }
    std::optional<SnapshotLoss> last_loss() const { return loss_; }
    uint64_t producer_dropped() const { return dropped; }

private:
    struct Slot {
        NetBuffer     buf;
        uint64_t      cap = 0;
        SlotMeta      meta;
        PayloadMap    map;      // the snapshot's payload axes (Snapshot::map points here while claimed)
    };

    static void fill(const Slot& s, uint32_t index, Snapshot* out);
    Slot slots[NetSource::kSlots];
    uint32_t published = CALIPER_LIVE_SLOT_NONE;
    uint32_t reading = CALIPER_LIVE_SLOT_NONE;
    uint32_t prev = CALIPER_LIVE_SLOT_NONE;
    uint64_t dropped = 0;
    std::optional<SnapshotLoss> loss_;

    uint64_t last_producer_seq = 0;
    caliper_net::Json shown_data_view, shown_axes = caliper_net::Json::array(), shown_tile;
};

}  // namespace caliper_live
