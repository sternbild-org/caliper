// live_series_ring.h: how a viewer applies wire protocol v3 SERIES deltas to
// the ring a SERIES live view reads (host-internal, header-only, portable).
// Shared by the native NetSeriesInbox (live_net_series_inbox.cpp) and the browser's
// (web/wasm/src/net_source.cpp).
//
// The ring holds M values; absolute value index i lives at ring[i % M], and
// `total` is one past the newest index held, which is the series_total a
// SERIES snapshot hands the live view (caliper/live_views.h). A delta carries
// the values start .. start + n - 1:
//   - a delta that starts past the end held leaves a gap, which reads as NaN
//     (ImPlot breaks the line there); only the gap's last M values matter;
//   - values a delta overlaps are replaced, but never ones older than the
//     window of the newest M, whose ring positions now hold newer values.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace caliper_live {

inline void series_ring_apply(float* ring, uint64_t M, uint64_t* total, uint64_t start,
                              const float* values, uint64_t n) {
    const uint64_t end = start + n;
    if (start > *total)
        for (uint64_t i = std::max(*total, start > M ? start - M : 0); i < start; ++i) ring[i % M] = NAN;
    const uint64_t newest = std::max(*total, end);
    const uint64_t lo = std::max<uint64_t>(start, newest > M ? newest - M : 0);
    for (uint64_t i = lo; i < end; ++i) ring[i % M] = values[i - start];
    *total = newest;
}

inline void series_step_ring_apply(int64_t* step_ring, uint64_t M, uint64_t prev_total,
                                   uint64_t start, const int64_t* steps, uint64_t n) {
    const uint64_t end = start + n;
    if (start > prev_total)
        for (uint64_t i = std::max(prev_total, start > M ? start - M : 0); i < start; ++i)
            step_ring[i % M] = INT64_MIN;
    const uint64_t newest = std::max(prev_total, end);
    const uint64_t lo = std::max<uint64_t>(start, newest > M ? newest - M : 0);
    for (uint64_t i = lo; i < end; ++i) step_ring[i % M] = steps ? steps[i - start] : INT64_MIN;
}

inline bool series_tail_valid(int64_t from, const std::vector<int64_t>& steps, size_t count) {
    return from >= 0 && count && steps.size() == count && steps.front() >= from &&
           std::adjacent_find(steps.begin(), steps.end(), std::greater_equal<int64_t>()) == steps.end();
}

// A complete step update replaces one suffix. The count is independent of the distance between steps.
// Both arrays are in chronological order, including after a restart or a capacity cut.
inline void series_replace_tail(float* ring, int64_t* steps, uint64_t capacity, uint64_t& count,
                                int64_t from, const float* values, const int64_t* coordinates, uint64_t n) {
    const uint64_t prefix = std::lower_bound(steps, steps + count, from) - steps;
    const uint64_t add = std::min(n, capacity);
    const uint64_t keep = std::min(prefix, capacity - add);
    if (keep && keep != prefix) {
        std::move(ring + prefix - keep, ring + prefix, ring);
        std::move(steps + prefix - keep, steps + prefix, steps);
    }
    std::copy_n(values + (n - add), add, ring + keep);
    std::copy_n(coordinates + (n - add), add, steps + keep);
    count = keep + add;
}

}  // namespace caliper_live
