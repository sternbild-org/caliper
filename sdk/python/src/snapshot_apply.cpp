// Submit snapshots through the selected view interface on the frame thread.
#include "snapshot_apply.h"

#include "compute/device/device_adapter.h"
#include "snapshot_slots.h"
#include <caliper/live_views.h>
#include <caliper/tensor.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace caliper_py {
namespace {

constexpr int kMaxStats = 8;

}  // namespace

SnapshotApply::SnapshotApply(std::mutex& mutex, bool heatmap_live_apply)
    : mu_(mutex), heatmap_live_apply_(heatmap_live_apply) {}

bool SnapshotApply::apply(CaliperCore* core, const LiveSnap& s, SnapshotSlots& slots, std::string& err) {
    // Pause accepts the snapshot but keeps the old display. Check earlier
    // reads before the new apply can add a GPU read of its own.
    const bool live = via_live_apply(s.kind);
    const bool adopted = !(live && caliper_core_live_paused(core));
    const bool retired = caliper_core_live_view_read_done(core, s.name.c_str()) == 1;
    const bool ok = apply_live(core, s, err);
    slots.after_apply(s, ok, adopted, retired, live);
    return ok;
}

void SnapshotApply::reset_counts_locked() {
    stats_unreadable_ = nonfinite_range_ = 0;
}

void SnapshotApply::forget_locked(const std::string& name) {
    last_range_.erase(name);
}

void SnapshotApply::clear_locked() {
    last_range_.clear();
}

bool SnapshotApply::via_live_apply(int32_t kind) const {
    return heatmap_live_apply_ ||
           (kind != CALIPER_LIVE_KIND_HEATMAP && kind != CALIPER_LIVE_KIND_IMAGE);
}

void SnapshotApply::resolve_stats(const LiveSnap& s, float* st, int* count, float* lo, float* hi) {
    *count = 0;
    *lo = s.vmin;
    *hi = s.vmax;
    if (s.stats && s.stats_count > 0) {
        const float* p = static_cast<const float*>(s.stats->host_pointer);
        if (p) {
            *count = std::min(s.stats_count, kMaxStats);
            std::memcpy(st, p, sizeof(float) * (size_t)*count);
        }
    }
    const uint32_t autos = s.flags & (CALIPER_LIVE_APPLY_AUTO_VMIN | CALIPER_LIVE_APPLY_AUTO_VMAX);
    if (!autos) return;
    if (*count < 2) {
        std::lock_guard<std::mutex> lk(mu_);
        ++stats_unreadable_;
    } else {
        if (s.flags & CALIPER_LIVE_APPLY_AUTO_VMIN) *lo = st[0];
        if (s.flags & CALIPER_LIVE_APPLY_AUTO_VMAX) *hi = st[1];
    }
    std::lock_guard<std::mutex> lk(mu_);
    if (!std::isfinite(*lo) || !std::isfinite(*hi) || *count < 2) {
        auto it = last_range_.find(s.name);
        if (it != last_range_.end()) { *lo = it->second.first; *hi = it->second.second; }
        else {
            *lo = std::isfinite(s.vmin) ? s.vmin : 0.0f;
            *hi = std::isfinite(s.vmax) ? s.vmax : 1.0f;
        }
        ++nonfinite_range_;
    }
    if (*lo == *hi) { *lo -= 0.5f; *hi += 0.5f; }
    if (*lo > *hi) std::swap(*lo, *hi);
    last_range_[s.name] = {*lo, *hi};
    if (*count < 2) *count = 2;
    st[0] = *lo;
    st[1] = *hi;
}

bool SnapshotApply::apply_live(CaliperCore* core, const LiveSnap& s, std::string& err) {
    float st[kMaxStats] = {0};
    int count = 0;
    float lo = s.vmin, hi = s.vmax;
    resolve_stats(s, st, &count, &lo, &hi);

    CaliperTensor t{};
    t.struct_size = sizeof t;
    t.data = s.payload->data;
    t.dtype = s.dtype;
    t.ndim = s.ndim;
    int64_t stride = 1;
    for (int i = s.ndim - 1; i >= 0; --i) {
        t.shape[i] = s.shape[i];
        t.strides[i] = stride;
        stride *= s.shape[i];
    }
    t.device = caliper::device::require_adapter(caliper::device::Export::NativeBuffer).kind();
    t.device_index = 0;
    t.stream = nullptr;

    if (!via_live_apply(s.kind)) {
        // embed v1.2 route; WAIT_GPU: the read has retired when this returns.
        // (CALIPER_LIVE_APPLY_WAIT_GPU is not a v1.2 flag: mapped below.)
        CaliperViewDesc d{};
        d.struct_size = sizeof d;
        d.name = s.name.c_str();
        d.tensor = &t;
        d.byte_offset = 0;
        d.colormap = s.colormap;
        d.vmin = lo;
        d.vmax = hi;
        d.flags = (s.flags & CALIPER_LIVE_APPLY_RAW ? CALIPER_VIEW_FLAG_RAW : 0u) |
                  CALIPER_VIEW_FLAG_WAIT_GPU;
        if (!caliper_core_view_tensor(core, &d)) {
            err = core_error(core, "view_tensor", s.name);
            return false;
        }
        return true;
    }

    CaliperTensor a{};
    if (s.aux) {
        a.struct_size = sizeof a;
        a.data = s.aux->data;
        a.dtype = CALIPER_DT_F32;
        a.ndim = 1;
        a.shape[0] = s.aux_n;
        a.strides[0] = 1;
        a.device = caliper::device::require_adapter(caliper::device::Export::NativeBuffer).kind();
    }
    CaliperLiveSeriesSnapshot update{};
    auto& snap = update.base;
    snap.struct_size = sizeof snap;
    if (!s.series_steps.empty()) {
        t.data = const_cast<float*>(s.series_values.data());
        t.shape[0] = s.series_values.size();
        t.device = CALIPER_DEV_CPU;
        snap.struct_size = sizeof update;
        update.axis = {s.series_steps.data(), 0};  // The slot holds the whole line.
    }
    snap.name = s.name.c_str();
    snap.kind = s.kind;
    snap.data = &t;
    snap.data_offset = 0;
    snap.aux = s.aux ? &a : nullptr;
    snap.aux_offset = 0;
    snap.stats = count > 0 ? st : nullptr;
    snap.stats_count = count;
    snap.colormap = s.colormap;
    snap.vmin = lo;
    snap.vmax = hi;
    snap.flags = s.flags & (CALIPER_LIVE_APPLY_RAW | CALIPER_LIVE_APPLY_AUTO_VMIN |
                            CALIPER_LIVE_APPLY_AUTO_VMAX | CALIPER_LIVE_APPLY_WAIT_GPU);
    snap.series_total = s.series_total;
    snap.points_dims = s.points_dims;
    snap.label_count = s.label_count;
    snap.seq = s.seq;
    snap.stamp_ns = s.stamp_ns;
    if (!caliper_core_live_apply(core, &snap)) {
        err = core_error(core, "live_apply", s.name);
        return false;
    }
    return true;
}

std::string core_error(CaliperCore* core, const char* fn, const std::string& name) {
    std::string e = caliper_core_last_error(core);
    return e.empty() ? std::string(fn) + "('" + name + "') failed" : e;
}

}  // namespace caliper_py
