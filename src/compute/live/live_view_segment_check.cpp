#include "compute/live/live_view_segment_check.h"

#include "caliper/live_net.h"
#include "compute/live/audio_gate.h"

#include <caliper/tensor.h>

#include <algorithm>

namespace caliper_live {

bool view_entry_ok(const StreamEntry& e) {
    if (e.struct_size < sizeof(StreamEntry) || !e.view_id) return false;
    const bool valid_kind =
        (e.kind >= CALIPER_LIVE_KIND_HEATMAP && e.kind <= CALIPER_LIVE_KIND_HISTOGRAM) ||
        (e.kind == CALIPER_LIVE_KIND_AUDIO && caliper_audio::enabled());
    if (!valid_kind || e.ndim < 1 || e.ndim > 4 || e.slot_count != kind_slots(e.kind))
        return false;
    switch (e.kind) {
        case CALIPER_LIVE_KIND_HEATMAP:
            if (e.dtype != CALIPER_DT_F32 || e.ndim != 2) return false;
            break;
        case CALIPER_LIVE_KIND_IMAGE:
            if (e.dtype != CALIPER_DT_U8 || e.ndim != 3 || e.shape[2] != 4) return false;
            break;
        case CALIPER_LIVE_KIND_POINTS:
            if (e.dtype != CALIPER_DT_F32 || e.ndim != 2 || e.shape[1] != 3 ||
                (e.aux_count && e.aux_count != e.shape[0]))
                return false;
            break;
        case CALIPER_LIVE_KIND_AUDIO:
            if (e.dtype != CALIPER_DT_F32 || e.ndim != 2 ||
                e.shape[0] < 1 || e.shape[0] > (int64_t)CALIPER_NET_AUDIO_MAX_FRAMES ||
                e.shape[1] < 1 || e.shape[1] > (int64_t)CALIPER_NET_AUDIO_MAX_CHANNELS ||
                (uint64_t)e.shape[0] > CALIPER_NET_RESOURCE_MAX_BYTES / ((uint64_t)e.shape[1] * sizeof(float)))
                return false;
            break;
        default:  // Series and histogram.
            if (e.dtype != CALIPER_DT_F32 || e.ndim != 1) return false;
            break;
    }
    if (e.kind != CALIPER_LIVE_KIND_POINTS && (e.aux_count || e.aux_bytes)) return false;
    uint64_t want = dtype_bytes(e.dtype);
    for (uint32_t i = 0; i < e.ndim; ++i) {
        if (e.shape[i] < 1 || __builtin_mul_overflow(want, (uint64_t)e.shape[i], &want))
            return false;
    }
    if (want == 0 || want != e.slot_bytes || e.aux_count < 0 ||
        (uint64_t)e.aux_count > e.aux_bytes / sizeof(float) ||
        e.segment_bytes < sizeof(CaliperLiveSegmentHeader) || e.segment_bytes % page_size())
        return false;
    return true;
}

bool view_segment_ok(const CaliperLiveSegmentHeader* h, const StreamEntry& e, int32_t producer,
                     Layout* checked) {
    CaliperLiveSegmentHeader layout{};
    layout.magic = h->magic;
    layout.version = h->version;
    layout.struct_size = h->struct_size;
    layout.slot_count = h->slot_count;
    layout.kind = h->kind;
    layout.view_id = h->view_id;
    layout.payload_bytes = h->payload_bytes;
    layout.aux_bytes = h->aux_bytes;
    layout.stats_bytes = h->stats_bytes;
    layout.segment_bytes = h->segment_bytes;
    std::copy_n(h->slot_offset, CALIPER_LIVE_SLOTS, layout.slot_offset);
    std::copy_n(h->aux_offset, CALIPER_LIVE_SLOTS, layout.aux_offset);
    std::copy_n(h->stats_offset, CALIPER_LIVE_SLOTS, layout.stats_offset);
    if (h->writer_pid != producer || layout.view_id != e.view_id || layout.kind != e.kind ||
        layout.slot_count != e.slot_count || layout.payload_bytes != e.slot_bytes ||
        layout.segment_bytes != e.segment_bytes || layout.stats_bytes != e.stats_bytes ||
        layout.aux_bytes != e.aux_bytes || !header_ok(&layout, e.segment_bytes, nullptr))
        return false;
    checked->series_offset = 0;
    if (layout.kind == CALIPER_LIVE_KIND_SERIES && layout.struct_size >= sizeof(CaliperLiveSeriesHeader)) {
        const auto expected = make_layout(layout.payload_bytes, 0, 1, true);
        if (!expected.series_offset || layout.segment_bytes != expected.segment_bytes ||
            layout.slot_offset[0] != expected.slot_offset[0] || layout.stats_offset[0] != expected.stats_offset[0])
            return false;
        checked->series_offset = expected.series_offset;
    }
    checked->slot_count = layout.slot_count;
    checked->segment_bytes = layout.segment_bytes;
    checked->payload_bytes = layout.payload_bytes;
    checked->stats_bytes = layout.stats_bytes;
    std::copy_n(layout.slot_offset, CALIPER_LIVE_SLOTS, checked->slot_offset);
    std::copy_n(layout.aux_offset, CALIPER_LIVE_SLOTS, checked->aux_offset);
    std::copy_n(layout.stats_offset, CALIPER_LIVE_SLOTS, checked->stats_offset);
    return true;
}

}  // namespace caliper_live
