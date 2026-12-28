// SnapshotApply resolves each panel range and submits its snapshot.
// The frame thread returns the core error on refusal. Any thread can read
// the fault counts under the render mutex. SnapshotSlots owns the claims.
#pragma once

#include "protocol/base/thread_safety.h"
#include <caliper/embed.h>

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <utility>

namespace caliper_py {

struct LiveSnap;
class SnapshotSlots;

// The frame thread applies complete snapshots. Readers and panel removal
// share the lock with slot retirement and the rest of the frame statistics.
class SnapshotApply {
public:
    SnapshotApply(std::mutex& mutex, bool heatmap_live_apply);

    bool heatmap_live_apply() const { return heatmap_live_apply_; }

    bool apply(CaliperCore* core, const LiveSnap& s, SnapshotSlots& slots, std::string& err);

    uint64_t unreadable_locked() const CALIPER_REQUIRES(mu_) { return stats_unreadable_; }
    uint64_t nonfinite_locked() const CALIPER_REQUIRES(mu_) { return nonfinite_range_; }

    void reset_counts_locked() CALIPER_REQUIRES(mu_);

    void forget_locked(const std::string& name) CALIPER_REQUIRES(mu_);

    void clear_locked() CALIPER_REQUIRES(mu_);

private:
    bool via_live_apply(int32_t kind) const;

    // Resolve the AUTO ends from the producer's stats (CPU side of the stats
    // buffer): a non-finite range (NaN/inf in the tensor) keeps the view's last
    // finite range, a constant one is widened. Writes the floats the core sees.
    void resolve_stats(const LiveSnap& s, float* st, int* count, float* lo, float* hi);

    bool apply_live(CaliperCore* core, const LiveSnap& s, std::string& err);

    std::mutex& mu_;
    const bool heatmap_live_apply_;
    std::map<std::string, std::pair<float, float>> last_range_ CALIPER_GUARDED_BY(mu_);
    uint64_t stats_unreadable_ CALIPER_GUARDED_BY(mu_) = 0;
    uint64_t nonfinite_range_ CALIPER_GUARDED_BY(mu_) = 0;
};

// Return the original error when the core supplies one.
std::string core_error(CaliperCore* core, const char* fn, const std::string& name);

}  // namespace caliper_py
