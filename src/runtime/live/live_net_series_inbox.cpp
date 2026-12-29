// A frame owns the rings and only borrows the detached deltas during the update.
#include "runtime/live/live_net_series_inbox.h"

#include "caliper/live_net.h"
#include "runtime/live/live_series_ring.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace caliper_live {

namespace wire = caliper_net::wire;

SeriesDelta NetSeriesInbox::decode(const wire::Series& s, bool timelines_listed) {
    SeriesDelta delta;
    delta.start = s.start;
    const size_t count = s.values.size / sizeof(float);
    delta.values.resize(count);
    std::memcpy(delta.values.data(), s.values.data, count * sizeof(float));
    if (timelines_listed) {
        if (s.stamps && s.stamps->is(CALIPER_NET_DTYPE_I64, 2) &&
            (size_t)s.stamps->shape[0] == count && s.stamps->shape[1] >= 1) {
            const size_t width = (size_t)s.stamps->shape[1];
            delta.steps.resize(count, INT64_MIN);
            for (size_t i = 0; i < count; ++i) {
                int64_t step = INT64_MIN;
                std::memcpy(&step, s.stamps->data + i * width * sizeof(int64_t), sizeof step);
                if (step != CALIPER_NET_STAMP_ABSENT) delta.steps[i] = step;
            }
        } else if (s.stamp && s.stamp->is(CALIPER_NET_DTYPE_I64, 1) && s.stamp->shape[0] >= 1) {
            int64_t step = INT64_MIN;
            std::memcpy(&step, s.stamp->data, sizeof step);
            delta.steps.assign(count, step == CALIPER_NET_STAMP_ABSENT ? INT64_MIN : step);
        }
    }
    return delta;
}

void NetSeriesInbox::push(SeriesDelta delta, uint64_t stamp) {
    const uint64_t end = delta.start + delta.values.size();
    if (delta.replace_from) {
        if (!series_tail_valid(*delta.replace_from, delta.steps, delta.values.size())) return;
        series_stamp = stamp;
        // Fold complete revisions while the frame thread is busy. Keep the earliest cut,
        // even if a later update replaces every pending sample.
        if (pending.empty() || !pending.back().replace_from) {
            pending.clear();
            pending_end = 0;
            pending.push_back(std::move(delta));
        } else {
            auto& tail = pending.back();
            const auto cut = std::lower_bound(tail.steps.begin(), tail.steps.end(), *delta.replace_from);
            tail.values.resize(cut - tail.steps.begin());
            tail.steps.erase(cut, tail.steps.end());
            tail.steps.insert(tail.steps.end(), delta.steps.begin(), delta.steps.end());
            tail.values.insert(tail.values.end(), delta.values.begin(), delta.values.end());
            tail.replace_from = std::min(*tail.replace_from, *delta.replace_from);
        }
        auto& tail = pending.back();
        if (tail.steps.size() >= CALIPER_NET_SERIES_RETAIN_MIN) {
            tail.steps.erase(tail.steps.begin(), tail.steps.end() - CALIPER_NET_SERIES_RETAIN_MIN);
            tail.values.erase(tail.values.begin(), tail.values.end() - CALIPER_NET_SERIES_RETAIN_MIN);
            tail.replace_from = 0;  // All earlier samples left the window, even after a rewind.
        }
        return;
    }
    series_stamp = stamp;
    if (!pending.empty() && pending.back().replace_from) pending.clear();
    pending_end = std::max(pending_end, end);
    pending.push_back(std::move(delta));
    // Values below the window of the newest end can never show: drop them,
    // so a frame thread that is not polling holds at most a window's worth.
    while (!pending.empty() && pending_end > kSeriesRing &&
           pending.front().start + pending.front().values.size() <= pending_end - kSeriesRing)
        pending.pop_front();
}

void NetSeriesInbox::drain(std::deque<SeriesDelta>& deltas, uint64_t& stamp) {
    deltas.swap(pending);
    pending_end = 0;
    stamp = series_stamp;
}

bool NetSeriesInbox::apply(const NetDevice& device, const std::deque<SeriesDelta>& deltas, uint64_t seq,
                           uint64_t stamp, Snapshot* out) {
    constexpr uint64_t M = kSeriesRing;
    // Reject an incomplete revision before any write to the line visible in this frame.
    for (const auto& d : deltas) {
        if (!d.replace_from) continue;
        if (!series_tail_valid(*d.replace_from, d.steps, d.values.size())) return false;
    }
    if (!ring) {
        if (!ring.allocate(device, M * sizeof(float))) return false;
        float* r = (float*)ring.data();
        for (uint64_t i = 0; i < M; ++i) r[i] = NAN;
        step_ring.assign(M, INT64_MIN);
    }
    float* values = (float*)ring.data();
    // Gaps read as NaN, overlaps replace values (live_series_ring.h).
    uint64_t copied = 0;
    for (const SeriesDelta& d : deltas) {
        if (by_step != d.replace_from.has_value()) {
            by_step = d.replace_from.has_value();
            ring_total = 0;
            has_series_steps = false;
        }
        if (by_step) {
            series_replace_tail(values, step_ring.data(), CALIPER_NET_SERIES_RETAIN_MIN, ring_total, *d.replace_from,
                                d.values.data(), d.steps.data(), d.values.size());
            has_series_steps = true;
            copied += d.values.size() * sizeof(float);
            continue;
        }
        const uint64_t prev_total = ring_total;
        if (!d.steps.empty()) has_series_steps = true;
        if (has_series_steps)
            series_step_ring_apply(step_ring.data(), M, prev_total, d.start,
                                   d.steps.empty() ? nullptr : d.steps.data(), d.values.size());
        series_ring_apply(values, M, &ring_total, d.start, d.values.data(), d.values.size());
        copied += d.values.size() * sizeof(float);
    }
    out->copied_bytes = copied;
    ring.describe(*out, M * sizeof(float));
    out->byte_offset = 0;
    out->aux_offset = 0;
    out->aux_count = 0;
    out->kind = CALIPER_LIVE_KIND_SERIES;
    out->dtype = CALIPER_DT_F32;
    out->ndim = 1;
    out->shape[0] = (int64_t)M;
    for (int i = 1; i < 4; ++i) out->shape[i] = 0;
    out->colormap = 0;
    out->flags = 0;
    out->vmin = 0.0f;
    out->vmax = 1.0f;
    out->stats = nullptr;
    out->stats_count = 0;
    out->series_total = ring_total;
    out->series_axis = {};
    if (by_step && ring_total) {
        // The published buffer includes the prefix already held by this source.
        int64_t cut = step_ring.front();
        for (const auto& d : deltas)
            if (d.replace_from) cut = std::min(cut, *d.replace_from);
        out->series_axis = {step_ring.data(), cut};
    }
    out->points_dims = 0;
    out->label_count = 0;
    out->slot = 0;
    out->seq = seq;
    out->stamp_ns = stamp;
    out->step = (has_series_steps && ring_total > 0) ? step_ring[(ring_total - 1) % M] : INT64_MIN;
    return true;
}

bool NetSeriesInbox::steps(uint64_t first, size_t count, std::vector<int64_t>* out) const {
    if (!has_series_steps || step_ring.size() != kSeriesRing)
        return false;
    if (first + count > ring_total || (ring_total > kSeriesRing && first < ring_total - kSeriesRing))
        return false;
    out->resize(count);
    for (size_t i = 0; i < count; ++i) (*out)[i] = step_ring[(first + i) % kSeriesRing];
    return true;
}

}  // namespace caliper_live
