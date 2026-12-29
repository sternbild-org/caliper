// SnapshotSlots protects producer buffers until the core releases its reads.
// Any thread can query claims. The frame thread settles them. Invalid
// snapshots throw before publication. SnapshotApply chooses the display range.
#pragma once

#include "compute/device/device_adapter.h"
#include "protocol/base/thread_safety.h"
#include <caliper/embed.h>
#include <caliper/tensor.h>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace caliper_py {

class LogRing;
class SharedBuffer;

// ---------------------------------------------------------------------------
// A completed snapshot holds shared pointers to the slot buffers until the
// core applies it. The render thread can release them without the GIL.
// ---------------------------------------------------------------------------
struct LiveSnap {
    std::string name;
    int32_t kind = 0;
    int slot = -1;                       // the producer's ring slot (claims)
    std::shared_ptr<caliper::device::Segment> payload;
    CaliperDType dtype = CALIPER_DT_F32;
    int32_t ndim = 0;
    int64_t shape[4] = {0, 0, 0, 0};
    std::shared_ptr<caliper::device::Segment> aux;             // POINTS labels (N,) f32 or nil
    int64_t aux_n = 0;
    std::shared_ptr<caliper::device::Segment> stats;           // CALIPER_LIVE stats floats, CPU-readable
    int32_t stats_count = 0;
    int32_t colormap = 0;
    float vmin = 0.0f, vmax = 1.0f;
    uint32_t flags = 0;                  // CALIPER_LIVE_APPLY_*
    uint64_t series_total = 0;
    std::vector<int64_t> series_steps;
    std::vector<float> series_values;
    int32_t points_dims = 0;
    int32_t label_count = 0;
    uint64_t seq = 0;
    uint64_t stamp_ns = 0;
};

// Producers submit complete messages. Only the frame thread takes them.
// The render queue and the claims share the mutex until the core closes.
class SnapshotSlots {
public:
    struct Counts {
        uint64_t published, superseded, drawn, deferred_takes, queued;
    };

    static LiveSnap prepare(const std::string& name, int kind, int slot, const SharedBuffer& payload,
                            const std::vector<int64_t>& shape, const std::string& dtype,
                            const SharedBuffer* aux, int64_t aux_n, const SharedBuffer* stats,
                            int stats_count, int colormap, float vmin, float vmax, uint32_t flags,
                            uint64_t series_total, int points_dims, int label_count, uint64_t seq,
                            uint64_t stamp_ns);

    explicit SnapshotSlots(std::mutex& mutex);

    void enqueue(LiveSnap&& s);

    void begin_sync(LiveSnap& s);

    // The slots of `name` the core may still read (claimed), oldest last.
    std::vector<int> reading_slots(const std::string& name);

    // SnapshotApply checks adoption and retirement on the frame thread
    // before it submits the snapshot. A refusal keeps the previous claims.
    void after_apply(const LiveSnap& s, bool ok, bool adopted, bool retired, bool via_live);

    // Release claims whose GPU reads retired (frame thread; never waits):
    // read_done == 1 frees every superseded payload. The current one stays
    // claimed: a points view draws it, and the hover of a heatmap or image reads it.
    void settle_prev_claims(CaliperCore* core);

    // A points payload can stay in use until the next snapshot's first frame
    // retires. In synchronous mode, draw until the previous read completes
    // or the loop reaches its iteration limit.
    void settle_sync(CaliperCore* core, const std::string& name, LogRing& log);

    // The caller holds the common mutex across the input and snapshot queues,
    // removal of a panel, or the complete read and reset of frame statistics.
    void take_locked(std::vector<LiveSnap>& draw) CALIPER_REQUIRES(mu_);

    void drawn_locked(uint64_t count) CALIPER_REQUIRES(mu_);

    Counts counts_locked() const CALIPER_REQUIRES(mu_);

    void reset_counts_locked() CALIPER_REQUIRES(mu_);

    void forget_locked(const std::string& name) CALIPER_REQUIRES(mu_);

    void clear_locked() CALIPER_REQUIRES(mu_);

private:
    // Slots of one view the core may still read (the claim rules of src/runtime/live/live_core.cpp):
    //   heatmap/image  cur while the view shows it (the hover reads it). The payload
    //                  before it is free when the view adopts cur, if its device
    //                  update retired by then, else it is prev until read_done;
    //   points         cur while it is current (drawn every frame), prev until
    //                  read_done (every superseded payload retired);
    //   series/hist    copied at apply: nothing.
    // A view that did not adopt a snapshot (the apply failed, or a paused display dropped it) keeps
    // the claims that it had.
    struct Claim {
        int taking = -1;   // being applied right now
        int cur = -1;      // the view's current payload
        int prev = -1;     // the payload before it
    };

    std::mutex& mu_;
    std::map<std::string, LiveSnap> queued_ CALIPER_GUARDED_BY(mu_);
    std::map<std::string, Claim> claims_ CALIPER_GUARDED_BY(mu_);
    uint64_t published_ CALIPER_GUARDED_BY(mu_) = 0;
    uint64_t superseded_ CALIPER_GUARDED_BY(mu_) = 0;
    uint64_t drawn_ CALIPER_GUARDED_BY(mu_) = 0;
    uint64_t deferred_takes_ CALIPER_GUARDED_BY(mu_) = 0;
};

}  // namespace caliper_py
