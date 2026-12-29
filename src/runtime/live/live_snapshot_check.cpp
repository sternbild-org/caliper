// Check imported tensors against the active renderer and its device adapter.
#include "runtime/live/live_snapshot_check.h"

#include "compute/device/device_adapter.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_panel_store.h"
#include "runtime/renderer/host_renderer.h"
#include "runtime/tensor_bridge/tensor_bridge.h"

#include <cstdio>

namespace caliper_live_views {
namespace {

constexpr uint32_t kKnownFlags = CALIPER_LIVE_APPLY_RAW | CALIPER_LIVE_APPLY_AUTO_VMIN |
                                 CALIPER_LIVE_APPLY_AUTO_VMAX | CALIPER_LIVE_APPLY_WAIT_GPU |
                                 CALIPER_LIVE_APPLY_STAMP_RELATIVE | CALIPER_LIVE_APPLY_HAS_STEP;
constexpr int64_t kMaxTexDim = 16384;

const char* dtype_name(CaliperDType d) {
    switch (d) {
        case CALIPER_DT_F32:  return "f32";
        case CALIPER_DT_F16:  return "f16";
        case CALIPER_DT_BF16: return "bf16";
        case CALIPER_DT_I64:  return "i64";
        case CALIPER_DT_I32:  return "i32";
        case CALIPER_DT_U8:   return "u8";
    }
    return "unknown";
}

std::string shape_str(const CaliperTensor& t) {
    std::string s = "(";
    for (int i = 0; i < t.ndim && i < 8; ++i) {
        if (i) s += ",";
        s += std::to_string(t.shape[i]);
    }
    return s + ")";
}

std::string describe(const CaliperTensor& t) {
    return "ndim=" + std::to_string(t.ndim) + " shape=" + shape_str(t) +
           " dtype=" + dtype_name(t.dtype);
}

bool contiguous(const CaliperTensor& t) {
    int64_t expect = 1;
    for (int i = t.ndim - 1; i >= 0; --i) {
        if (t.shape[i] != 1 && t.strides[i] != expect) return false;
        expect *= t.shape[i];
    }
    return true;
}

}  // namespace

const char* kind_name(int32_t k) {
    switch (k) {
        case CALIPER_LIVE_KIND_HEATMAP:   return "heatmap";
        case CALIPER_LIVE_KIND_IMAGE:     return "image";
        case CALIPER_LIVE_KIND_POINTS:    return "points";
        case CALIPER_LIVE_KIND_SERIES:    return "series";
        case CALIPER_LIVE_KIND_HISTOGRAM: return "histogram";
        case kKindScene:                  return "scene";
        case kKindAudio:                  return "audio";
        default:                          return "?";
    }
}

bool validate(CaliperCore* core, const CaliperLiveSnapshot& s, std::string* why) {
    auto no = [&](const std::string& w) { *why = w; return false; };
    if (s.kind == kKindScene)
        return no("bad kind 6 for a snapshot: a scene view takes the scene messages of Caliper Net wire protocol 3.2");
    if (s.kind < CALIPER_LIVE_KIND_HEATMAP || s.kind > CALIPER_LIVE_KIND_HISTOGRAM)
        return no("bad kind " + std::to_string(s.kind) +
                  " (1 heatmap, 2 image, 3 points, 4 series, 5 histogram)");
    if (s.flags & ~kKnownFlags) {
        char b[96];
        std::snprintf(b, sizeof b, "unknown flag bits 0x%x (CALIPER_LIVE_APPLY_* only)",
                      (unsigned)(s.flags & ~kKnownFlags));
        return no(b);
    }
    if (s.stats_count < 0) return no("stats_count must be >= 0");
    if (s.stats_count > 0 && !s.stats) return no("stats is NULL but stats_count > 0");
    if (!s.data) return no("null data tensor");
    const CaliperTensor& d = *s.data;
    const char* kn = caliper_live_views::kind_name(s.kind);
    if (d.ndim < 1 || d.ndim > 8) return no("data ndim must be 1..8; got " + std::to_string(d.ndim));
    const bool imported = d.device != CALIPER_DEV_CPU;
    auto* adapter = caliper::device::find(d.device);
    const auto paired = core->renderer->interop_device();
    const auto* row = caliper::device::description(paired);
    const bool native = row && row->supports(caliper::device::Export::NativeBuffer);
    if (!adapter || (imported && (!native || paired != d.device))) {
        auto* active = native ? caliper::device::find(paired) : nullptr;
        return no(active ? std::string("device must be CPU or ") + active->capabilities(0).device_name
                         : "device must be CPU");
    }
    if (!d.data) return no(std::string("null ") + adapter->capabilities(d.device_index).buffer_name);
    for (int i = 0; i < d.ndim; ++i)
        if (d.shape[i] < 1) return no(std::string("every dim must be >= 1; got shape ") + shape_str(d));
    if (!contiguous(d))
        return no("payload must be row-major contiguous (strides in elements); make it "
                  "contiguous first");
    const bool f32 = d.dtype == CALIPER_DT_F32;
    if ((f32 || imported) && s.data_offset % 4 != 0)
        return no("data_offset must be a multiple of 4; got " + std::to_string(s.data_offset));

    switch (s.kind) {
        case CALIPER_LIVE_KIND_HEATMAP:
            if (!f32 || d.ndim != 2)
                return no(std::string(kn) + " wants a 2-D f32 (H,W) payload; got " + describe(d));
            if (d.shape[0] > kMaxTexDim || d.shape[1] > kMaxTexDim)
                return no("dims must be in 1..16384; got " + shape_str(d));
            if (!caliper_host::colormap_lut(s.colormap))
                return no("bad colormap " + std::to_string(s.colormap) + " (expected 0..15)");
            break;
        case CALIPER_LIVE_KIND_IMAGE:
            if (d.dtype != CALIPER_DT_U8 || d.ndim != 3 || d.shape[2] != 4)
                return no(std::string(kn) + " wants a 3-D u8 (H,W,4) RGBA payload; got " + describe(d));
            if (d.shape[0] > kMaxTexDim || d.shape[1] > kMaxTexDim)
                return no("dims must be in 1..16384; got " + shape_str(d));
            break;
        case CALIPER_LIVE_KIND_POINTS: {
            if (!f32 || d.ndim != 2 || d.shape[1] != 3)
                return no(std::string(kn) + " wants a 2-D f32 (N,3) payload (2-D callers pad "
                          "z = 0); got " + describe(d));
            if ((uint64_t)d.shape[0] > 0xffffffffull)
                return no("points: N must be <= 2^32-1; got " + std::to_string(d.shape[0]));
            if (s.points_dims != 2 && s.points_dims != 3)
                return no("points_dims must be 2 or 3; got " + std::to_string(s.points_dims));
            if (s.label_count < 0)
                return no("label_count must be >= 0; got " + std::to_string(s.label_count));
            if (imported && s.data_offset / 4 > 0xffffffffull)
                return no("points: data_offset / 4 must fit 32 bits");
            if (s.label_count > 0 && !s.aux)
                return no("label_count > 0 needs aux labels (N,) f32; aux is NULL");
            if (s.aux) {
                const CaliperTensor& a = *s.aux;
                if (a.dtype != CALIPER_DT_F32 || a.ndim != 1 || a.shape[0] != d.shape[0])
                    return no("aux must be (N,) f32 with N = " + std::to_string(d.shape[0]) +
                              "; got " + describe(a));
                if (!contiguous(a)) return no("aux must be contiguous");
                if (a.device != d.device)
                    return no("aux must live on the same device as data");
                if (!a.data) return no("null aux pointer");
                if (s.aux_offset % 4 != 0)
                    return no("aux_offset must be a multiple of 4; got " + std::to_string(s.aux_offset));
                if (imported && s.aux_offset / 4 > 0xffffffffull)
                    return no("points: aux_offset / 4 must fit 32 bits");
                if (s.label_count == 0 && !caliper_host::colormap_lut(s.colormap))
                    return no("bad colormap " + std::to_string(s.colormap) +
                              " (expected 0..15)");
            }
            break;
        }
        case CALIPER_LIVE_KIND_SERIES:
        case CALIPER_LIVE_KIND_HISTOGRAM:
            if (!f32 || d.ndim != 1)
                return no(std::string(kn) + " wants a 1-D f32 payload; got " + describe(d));
            break;
    }
    return true;
}

}  // namespace caliper_live_views
