// Copy each payload into a free buffer before the frame thread can claim it.
#include "runtime/live/live_net_snapshot_slots.h"

#include "caliper/live_net.h"
#include "runtime/live/live_net_selection_map.h"
#include "runtime/live/live_net_source_internal.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <utility>

namespace caliper_live {

namespace wire = caliper_net::wire;
using caliper_net::Json;

namespace {

constexpr uint32_t kNone = CALIPER_LIVE_SLOT_NONE;
constexpr size_t kStatsFloats = CALIPER_LIVE_STATS_BYTES / sizeof(float);   // 64

uint64_t align_up(uint64_t v, uint64_t a) { return (v + a - 1) / a * a; }

// A snapshot's axes and tile (wire protocol v3, "Payload axes").
PayloadMap payload_map(const Json& axes, const Json& tile) {
    PayloadMap m;
    if (axes.is_array())
        for (size_t i = 0; i < axes.size(); ++i) {
            const Json& a = axes.at(i);
            if (!a.is_object()) continue;
            PayloadAxis ax;
            ax.dim = str_or(a.find("dim"), "");
            ax.start = int_or(a.find("start"), 0);
            ax.step = int_or(a.find("step"), 1);
            ax.count = int_or(a.find("count"), 0);
            ax.size = int_or(a.find("size"), 0);
            m.axes.push_back(std::move(ax));
        }
    if (tile.is_object()) {
        m.tile_rows = int_or(tile.find("rows"), 0);
        m.tile_cols = int_or(tile.find("cols"), 0);
    }
    return m;
}

}  // namespace

NetSnapshotSlots::Layout NetSnapshotSlots::layout(const wire::Snapshot& s, uint32_t kind, bool timelines_listed) {
    const auto& d = s.data;
    // The slot layout: payload, aux, stats (64 f32).
    SlotMeta m;
    m.kind = kind;
    m.colormap = (int32_t)s.colormap;
    m.flags = (uint32_t)(s.flags & (CALIPER_LIVE_SNAP_AUTO_VMIN | CALIPER_LIVE_SNAP_AUTO_VMAX | CALIPER_LIVE_SNAP_RAW));
    m.vmin = (float)s.vmin;
    m.vmax = (float)s.vmax;
    m.stamp_ns = s.stamp_ns;
    m.sample_rate = kind == CALIPER_LIVE_KIND_AUDIO ? s.sample_rate : 0u;
    // The step is the first value of the stamp, when VIEWS listed the sequence `step` first.
    if (timelines_listed && s.stamp && s.stamp->is(CALIPER_NET_DTYPE_I64, 1) && s.stamp->shape[0] >= 1) {
        int64_t step = 0;
        std::memcpy(&step, s.stamp->data, sizeof step);
        if (step != CALIPER_NET_STAMP_ABSENT) m.step = step;
    }
    uint64_t payload = d.size;
    int64_t n_points = 0, dims = 0;
    if (kind == CALIPER_LIVE_KIND_POINTS) {
        n_points = d.shape[0];
        dims = d.shape[1];
        payload = (uint64_t)n_points * 3 * sizeof(float);
        m.dtype = CALIPER_DT_F32;
        m.ndim = 2;
        m.shape[0] = n_points;
        m.shape[1] = 3;
        m.points_dims = (int32_t)dims;
        m.label_count = s.aux ? (int32_t)std::min<uint64_t>(s.label_count.value_or(0), INT32_MAX) : 0;
    } else {
        m.dtype = kind == CALIPER_LIVE_KIND_IMAGE ? CALIPER_DT_U8 : CALIPER_DT_F32;
        m.ndim = (int32_t)d.shape.size();
        for (size_t i = 0; i < d.shape.size(); ++i) m.shape[i] = d.shape[i];
    }
    const uint64_t aux_bytes = s.aux ? s.aux->size : 0;
    m.aux_count = s.aux ? (int64_t)(aux_bytes / sizeof(float)) : 0;
    m.aux_offset = s.aux ? align_up(payload, 256) : 0;
    m.stats_offset = align_up(s.aux ? m.aux_offset + aux_bytes : payload, 256);
    m.stats_count = (int32_t)std::min<size_t>(s.stats.size(), kStatsFloats);
    return {m, payload, aux_bytes};
}

uint32_t NetSnapshotSlots::free_slot() const {
    for (uint32_t i = 0; i < NetSource::kSlots; ++i)
        if (i != published && i != reading && i != prev) return i;
    return kNone;
}

bool NetSnapshotSlots::write(uint32_t index, const Layout& layout, const wire::Snapshot& s,
                             const NetDevice& device, uint64_t& cap) {
    const auto& [m, payload, aux_bytes] = layout;
    const auto& d = s.data;
    const uint64_t need = m.stats_offset + CALIPER_LIVE_STATS_BYTES;
    Slot& slot = slots[index];
    if (slot.cap < need) {
        cap = align_up(need, NetSource::kSlotGrain);
        if (!slot.buf.allocate(device, cap)) return false;
        slot.cap = cap;
    }
    uint8_t* base = (uint8_t*)slot.buf.data();
    if (m.kind == CALIPER_LIVE_KIND_POINTS) {
        float* dst = (float*)base;
        if (d.shape[1] == 3) {
            std::memcpy(dst, d.data, (size_t)payload);
        } else {
            for (int64_t i = 0; i < d.shape[0]; ++i) {
                float xy[2];
                std::memcpy(xy, d.data + (size_t)i * 8, 8);
                dst[i * 3 + 0] = xy[0];
                dst[i * 3 + 1] = xy[1];
                dst[i * 3 + 2] = 0.0f;
            }
        }
        if (s.aux) std::memcpy(base + m.aux_offset, s.aux->data, (size_t)aux_bytes);
    } else {
        std::memcpy(base, d.data, d.size);
    }
    float* stats = (float*)(base + m.stats_offset);
    for (size_t i = 0; i < kStatsFloats; ++i) stats[i] = i < s.stats.size() ? (float)s.stats[i] : NAN;

    slot.map = payload_map(s.axes, s.tile);
    return true;
}

void NetSnapshotSlots::describe(uint32_t index, const Layout& layout, Snapshot& snapshot) const {
    const Slot& slot = slots[index];
    const SlotMeta& m = layout.meta;
    slot.buf.describe(snapshot, slot.cap);
    snapshot.kind = m.kind;
    snapshot.dtype = m.dtype;
    snapshot.ndim = m.ndim;
    std::copy(std::begin(m.shape), std::end(m.shape), snapshot.shape);
    snapshot.step = m.step;
    snapshot.sample_rate = m.sample_rate;
    snapshot.map = &slot.map;
    snapshot.copied_bytes = layout.payload;
}

void NetSnapshotSlots::show(const wire::Snapshot& s) {
    shown_data_view = s.data_view;
    shown_axes = s.axes;
    shown_tile = s.tile;
}

void NetSnapshotSlots::describe_event(wire::Event& e, uint32_t sub, bool selection, uint32_t kind,
                                      const Json& offer) const {
    if (selection && e.type == "select")
        add_selection_items({kind, offer, shown_data_view, shown_axes, shown_tile}, &e.detail);
    e.sub = sub;
    if (last_producer_seq) e.seq = last_producer_seq;
    if (shown_data_view.is_object()) e.data_view = shown_data_view;
}

void NetSnapshotSlots::publish(uint32_t index, const Layout& layout, uint64_t producer_seq, uint64_t seq) {
    if (last_producer_seq && producer_seq > last_producer_seq + 1) dropped += producer_seq - last_producer_seq - 1;
    last_producer_seq = producer_seq;
    SlotMeta m = layout.meta;
    m.seq = seq;
    m.copied = layout.payload + layout.aux_bytes;
    slots[index].meta = m;
    published = index;
}

bool NetSnapshotSlots::take(uint64_t after_seq, Snapshot* out) {
    if (published == kNone) return false;
    const Slot& s = slots[published];
    if (s.meta.seq <= after_seq) return false;
    prev = reading;
    reading = published;
    fill(s, reading, out);
    return true;
}

void NetSnapshotSlots::fill(const Slot& s, uint32_t index, Snapshot* out) {
    const SlotMeta& m = s.meta;
    s.buf.describe(*out, s.cap);
    out->byte_offset = 0;
    out->aux_offset = m.aux_offset;
    out->aux_count = m.aux_count;
    out->kind = m.kind;
    out->dtype = m.dtype;
    out->ndim = m.ndim;
    for (int i = 0; i < 4; ++i) out->shape[i] = m.shape[i];
    out->colormap = m.colormap;
    out->flags = m.flags;
    out->vmin = m.vmin;
    out->vmax = m.vmax;
    out->stats = (const float*)((const uint8_t*)s.buf.data() + m.stats_offset);
    out->stats_count = m.stats_count;
    out->series_total = 0;
    out->points_dims = m.points_dims;
    out->label_count = m.label_count;
    out->slot = index;
    out->seq = m.seq;
    out->stamp_ns = m.stamp_ns;
    out->step = m.step;
    out->sample_rate = m.sample_rate;
    out->map = s.map.axes.empty() ? nullptr : &s.map;
    out->copied_bytes = m.copied;
}

}  // namespace caliper_live
