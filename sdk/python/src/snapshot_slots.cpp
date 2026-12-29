// Slot safety (the tearing-free rule): a slot the core may still read is
// CLAIMED and reported by reading_slots(); the producer never rewrites a
// claimed slot nor its last published one. Claims (live_views.h rules): the
// slot being applied; heatmap/image: the current payload while the view shows it
// (the hover reads it), and the payload before it until
// caliper_core_live_view_read_done() is 1 when its device update had not retired
// at adoption; points: the current payload while it is current (drawn every
// frame) and the previous one until read_done; series/histogram: none (copied
// at apply). A view that adopts no snapshot keeps its claims. A queued
// snapshot of a view is taken only once its previous claim cleared. The v1.2
// route (switch off: caliper_core_view_tensor + WAIT_GPU on this thread) has
// retired its read when the call returns, so it leaves no claim.
#include "snapshot_slots.h"

#include "dlpack.h"
#include "log_ring.h"
#include "shared_buffer.h"
#include <caliper/live_views.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <thread>
#include <utility>

namespace caliper_py {

LiveSnap SnapshotSlots::prepare(const std::string& name, int kind, int slot, const SharedBuffer& payload,
                        const std::vector<int64_t>& shape, const std::string& dtype,
                        const SharedBuffer* aux, int64_t aux_n, const SharedBuffer* stats,
                        int stats_count, int colormap, float vmin, float vmax, uint32_t flags,
                        uint64_t series_total, int points_dims, int label_count, uint64_t seq,
                        uint64_t stamp_ns) {
    if (name.empty()) throw std::invalid_argument("publish_live: empty view name");
    if (shape.empty() || shape.size() > 4)
        throw std::invalid_argument("publish_live: payload ndim must be 1..4");
    DLDataType dl{};
    size_t item = 0;
    LiveSnap s;
    if (!dtype_from_name(dtype, &dl, &s.dtype, &item))
        throw std::invalid_argument("publish_live: dtype must be 'float32' or 'uint8'");
    size_t n = 1;
    for (size_t i = 0; i < shape.size(); ++i) { s.shape[i] = shape[i]; n *= (size_t)shape[i]; }
    if (n * item > payload.nbytes())
        throw std::invalid_argument("publish_live: shape exceeds the payload buffer");
    s.name = name;
    s.kind = kind;
    s.slot = slot;
    s.payload = payload.buffer();
    s.ndim = (int32_t)shape.size();
    if (aux) {
        if ((size_t)aux_n * sizeof(float) > aux->nbytes())
            throw std::invalid_argument("publish_live: aux_n exceeds the aux buffer");
        s.aux = aux->buffer();
        s.aux_n = aux_n;
    }
    if (stats) {
        s.stats = stats->buffer();
        s.stats_count = std::max(0, std::min<int>(stats_count, (int)(stats->nbytes() / sizeof(float))));
    }
    s.colormap = colormap;
    s.vmin = vmin;
    s.vmax = vmax;
    s.flags = flags;
    s.series_total = series_total;
    s.points_dims = points_dims;
    s.label_count = label_count;
    s.seq = seq;
    s.stamp_ns = stamp_ns;
    return s;
}

SnapshotSlots::SnapshotSlots(std::mutex& mutex) : mu_(mutex) {}

void SnapshotSlots::enqueue(LiveSnap&& s) {
    const auto& name = s.name;
    std::lock_guard<std::mutex> lk(mu_);
    auto it = queued_.find(name);
    if (it != queued_.end()) {
        it->second = std::move(s);
        ++superseded_;
    } else {
        queued_.emplace(name, std::move(s));
    }
    ++published_;
}

void SnapshotSlots::begin_sync(LiveSnap& s) {
    std::lock_guard<std::mutex> lk(mu_);
    ++published_;
    claims_[s.name].taking = s.slot;
    s.flags |= CALIPER_LIVE_APPLY_WAIT_GPU;  // Synchronous reads retire before return.
}

std::vector<int> SnapshotSlots::reading_slots(const std::string& name) {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<int> r;
    auto it = claims_.find(name);
    if (it == claims_.end()) return r;
    for (int s : {it->second.taking, it->second.cur, it->second.prev})
        if (s >= 0 && std::find(r.begin(), r.end(), s) == r.end()) r.push_back(s);
    return r;
}

void SnapshotSlots::after_apply(const LiveSnap& s, bool ok, bool adopted, bool retired, bool via_live) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = claims_.find(s.name);
    if (it == claims_.end()) return;   // the view was removed during the apply
    Claim& c = it->second;
    c.taking = -1;
    if (!ok || !adopted) return;    // the view keeps its previous payload, and its claims
    const bool copies = s.kind == CALIPER_LIVE_KIND_SERIES || s.kind == CALIPER_LIVE_KIND_HISTOGRAM;
    if (!via_live || copies) {
        c.cur = -1;
        c.prev = -1;
        return;
    }
    // A points view draws the payload before this one until a frame with this one retired.
    // A heatmap or image view left the payload before this one. That payload is free at once
    // when its device update retired, as in an attached session (live_core.cpp). No earlier
    // claim is in prev here, because a take waits until prev is clear.
    const bool texture = s.kind == CALIPER_LIVE_KIND_HEATMAP || s.kind == CALIPER_LIVE_KIND_IMAGE;
    if (!(texture && retired) && c.cur >= 0 && c.cur != s.slot) c.prev = c.cur;
    c.cur = s.slot;
}

void SnapshotSlots::settle_prev_claims(CaliperCore* core) {
    std::vector<std::string> names;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& kv : claims_)
            if (kv.second.prev >= 0) names.push_back(kv.first);
    }
    for (auto& n : names) {
        if (caliper_core_live_view_read_done(core, n.c_str())) {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = claims_.find(n);
            if (it == claims_.end()) continue;
            it->second.prev = -1;
        }
    }
}

void SnapshotSlots::settle_sync(CaliperCore* core, const std::string& name, LogRing& log) {
    // A longer pause frees CPU time but delays the next check for a completed read.
    constexpr int kReadPollUs = 500;
    for (int i = 0; i < 2000; ++i) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = claims_.find(name);
            if (it == claims_.end() || it->second.prev < 0) return;
        }
        if (caliper_core_live_view_read_done(core, name.c_str())) {
            std::lock_guard<std::mutex> lk(mu_);
            claims_[name].prev = -1;
            return;
        }
        caliper_core_frame(core);
        std::this_thread::sleep_for(std::chrono::microseconds(kReadPollUs));
    }
    log.push(2, ("publish_live('" + name + "'): previous payload read still pending after the draw loop").c_str());
    std::lock_guard<std::mutex> lk(mu_);
    claims_[name].prev = -1;
}

void SnapshotSlots::take_locked(std::vector<LiveSnap>& draw) {
    for (auto it = queued_.begin(); it != queued_.end();) {
        Claim& c = claims_[it->first];
        if (c.prev >= 0) {
            ++deferred_takes_;
            ++it;
            continue;
        }
        c.taking = it->second.slot;
        draw.push_back(std::move(it->second));
        it = queued_.erase(it);
    }
}

void SnapshotSlots::drawn_locked(uint64_t count) {
    drawn_ += count;
}

SnapshotSlots::Counts SnapshotSlots::counts_locked() const {
    return {published_, superseded_, drawn_, deferred_takes_, (uint64_t)queued_.size()};
}

void SnapshotSlots::reset_counts_locked() {
    published_ = superseded_ = drawn_ = deferred_takes_ = 0;
}

void SnapshotSlots::forget_locked(const std::string& name) {
    claims_.erase(name);
    queued_.erase(name);
}

void SnapshotSlots::clear_locked() {
    queued_.clear();
    claims_.clear();
}

}  // namespace caliper_py
