// Copy the CPU-visible samples of a series or histogram snapshot.
// The payload owns the copy and borrows the snapshot only during the call.
// The apply methods return false with a reason when the tensor has no CPU view.
#include "runtime/live/live_value_payload.h"

#include "caliper/live_views.h"
#include "caliper/live_net.h"
#include "runtime/live/live_series_ring.h"
#include "compute/device/device_adapter.h"
#include "runtime/live/live_snapshot_check.h"   // kind_name

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

namespace caliper_live_views {
namespace {

// CPU pointer to `bytes` of a SERIES/HISTOGRAM payload, or NULL with *why.
const uint8_t* cpu_view(const CaliperTensor& t, uint64_t off, uint64_t bytes,
                        int32_t kind, std::string* why) {
    auto view = caliper::device::wrap(t, off, bytes, *why);
    if (!view) return nullptr;
    if (!view->host_pointer) {
        *why = std::string(caliper_live_views::kind_name(kind)) + " needs a CPU-visible payload in shared storage";
        return nullptr;
    }
    return static_cast<const uint8_t*>(view->host_pointer);
}

}  // namespace

size_t ValuePayload::nearest(double x) const {
    if (!coordinates)
        return static_cast<size_t>(std::clamp(std::round(x - double(first)), 0.0, double(values.size() - 1)));
    const auto& steps = coordinates->steps;
    const auto it = std::lower_bound(steps.begin(), steps.end(), x);
    if (it == steps.end()) return steps.size() - 1;
    size_t i = it - steps.begin();
    if (i && x - double(steps[i - 1]) < double(steps[i]) - x) --i;
    return i;
}

bool ValuePayload::apply_series(const CaliperLiveSnapshot& s, std::string* why) {
    const CaliperTensor& d = *s.data;
    const uint64_t M = (uint64_t)d.shape[0];
    const uint8_t* base = cpu_view(d, s.data_offset, M * 4u, s.kind, why);
    if (!base) return false;
    const float* ring = (const float*)base;
    const uint64_t total = s.series_total;
    const uint64_t count = std::min(total, M);
    const uint64_t first = total - count;
    if (s.struct_size >= sizeof(CaliperLiveSeriesSnapshot)) {
        const auto& axis = reinterpret_cast<const CaliperLiveSeriesSnapshot&>(s).axis;
        if (!axis.steps || !total || count != total || axis.replace_from < 0 ||
            axis.steps[0] < axis.replace_from ||
            std::adjacent_find(axis.steps, axis.steps + count, std::greater_equal<int64_t>()) != axis.steps + count) {
            *why = "A series needs one increasing step per sample.";
            return false;
        }
        // A shared segment supplies only the suffix since the last take. Keep the older prefix
        // even when a replacement comes from a new writer with a smaller sequence number.
        if (!coordinates) coordinates.emplace();
        auto& steps = coordinates->steps;
        uint64_t size = steps.size();
        const auto capacity = std::min<uint64_t>(size + count, CALIPER_NET_SERIES_RETAIN_MIN);
        values.resize(capacity);
        steps.resize(capacity);
        caliper_live::series_replace_tail(values.data(), steps.data(), capacity, size,
                                          axis.replace_from, ring, axis.steps, count);
        steps.resize(size);
        values.resize(size);
        coordinates->from = axis.replace_from;
        this->first = 0;
        return true;
    }
    coordinates.reset();
    values.resize((size_t)count);
    for (uint64_t j = 0; j < count; ++j) values[(size_t)j] = ring[(first + j) % M];
    this->first = first;
    return true;
}

bool ValuePayload::apply_histogram(const CaliperLiveSnapshot& s, std::string* why) {
    const CaliperTensor& d = *s.data;
    const uint64_t B = (uint64_t)d.shape[0];
    const uint8_t* base = cpu_view(d, s.data_offset, B * 4u, s.kind, why);
    if (!base) return false;
    const float* bins = (const float*)base;
    coordinates.reset();
    values.assign(bins, bins + B);
    // Range: stats[0..1] (lo, hi). Missing or non-finite: bin indices [0, B).
    float lo = 0.0f, hi = (float)B;
    if (s.stats && s.stats_count >= 2 && std::isfinite(s.stats[0]) &&
        std::isfinite(s.stats[1])) {
        lo = s.stats[0];
        hi = s.stats[1];
        if (hi < lo) std::swap(lo, hi);
        if (hi == lo) { lo -= 0.5f; hi += 0.5f; }
    }
    this->lo = lo;
    this->hi = hi;
    return true;
}

}  // namespace caliper_live_views
