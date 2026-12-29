// Copy the CPU-visible samples of a series or histogram snapshot.
// The payload owns the copy and borrows the snapshot only during the call.
// The apply methods return false with a reason when the tensor has no CPU view.
#include "runtime/live/live_value_payload.h"

#include "caliper/live_views.h"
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

bool ValuePayload::apply_series(const CaliperLiveSnapshot& s, std::string* why, const Axis* axis) {
    const CaliperTensor& d = *s.data;
    const uint64_t M = (uint64_t)d.shape[0];
    const uint8_t* base = cpu_view(d, s.data_offset, M * 4u, s.kind, why);
    if (!base) return false;
    const float* ring = (const float*)base;
    const uint64_t total = s.series_total;
    const uint64_t count = std::min(total, M);
    const uint64_t first = total - count;
    if (axis && (axis->steps.size() != count || axis->steps.empty() || axis->steps.front() < 0 ||
                 std::adjacent_find(axis->steps.begin(), axis->steps.end(), std::greater_equal<int64_t>()) !=
                     axis->steps.end())) {
        *why = "A series needs one increasing step per sample.";
        return false;
    }
    if (axis) coordinates = *axis;
    else coordinates.reset();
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
