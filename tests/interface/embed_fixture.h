#pragma once
#include <doctest/doctest.h>
#include "../support/gpu_skip.h"

#include <caliper/embed.h>

// White-box internals for the §7 host-axis byte-compare (last case): the embed
// core wires its renderer into the process bridge at attach, so we drive the
// SAME public tensor_bridge.v1 service and read the texture back through the
// renderer, comparing to the shared CPU reference the gfx rows use.
#include <caliper/tensor.h>
#include <caliper/services/tensor_bridge_v1.h>
#include <caliper/services/metrics_v1.h>   // v1.1 get_service: the Compass case
#include <caliper/services/metrics_v1_1.h> // C0b: the metrics READ surface (Arrow)
#include <caliper/services/jobs_v1.h>      // v1.1 get_service: cross-thread producer
#include <caliper/services/log_v1.h>       // v1.1 log routing
#include <caliper/arrow_c.h>               // C0b: drain metrics.v1_1 Arrow streams
#include "runtime/instrument_host/host_services.h"
#include "core/stores/metrics_store.h"          // caliper_host::host_metrics_store() (reader)
#include "runtime/tensor_bridge/tensor_bridge.h"          // caliper_host::expand_u8_to_rgba8 (shared ref)
#include "runtime/renderer/host_renderer.h"
#include "protocol/base/app_paths.h"              // caliper::app_data_path (data_dir routing)
#include "../support/test_temp.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using PanelDesc = CaliperViewDesc;

namespace {

CaliperCoreDesc base_desc() {
    CaliperCoreDesc d{};
    d.struct_size = sizeof(CaliperCoreDesc);
    d.renderer = CALIPER_RENDERER_DEFAULT;
    d.instruments_dir = CALIPER_TEST_INSTRUMENTS_DIR;   // build/instruments: hello_world lives here
    return d;
}

CaliperCanvasDesc offscreen_desc(int w, int h) {
    CaliperCanvasDesc c{};
    c.struct_size = sizeof(CaliperCanvasDesc);
    c.mode = CALIPER_CANVAS_OFFSCREEN;
    c.width = w;
    c.height = h;
    c.content_scale = 1.0f;
    return c;
}

// A frame is "drawn" if some pixel is markedly brighter than the ~(13,13,20)
CaliperTensor make_tensor(void* data, CaliperDType dt, std::vector<int64_t> shape,
                          CaliperDeviceKind dev) {
    CaliperTensor t{};
    t.struct_size = sizeof t;
    t.data = data;
    t.dtype = dt;
    t.ndim = (int32_t)shape.size();
    for (int i = 0; i < t.ndim; ++i) t.shape[i] = shape[i];
    int64_t st = 1;
    for (int i = t.ndim - 1; i >= 0; --i) { t.strides[i] = st; st *= t.shape[i]; }
    t.device = dev;
    return t;
}

PanelDesc make_view(const char* name, const CaliperTensor* t, uint32_t flags,
                          int32_t cm = 0, float vmin = 0.0f, float vmax = 1.0f,
                          uint64_t byte_offset = 0) {
    PanelDesc d{};
    d.struct_size = sizeof d;
    d.name = name;
    d.tensor = t;
    d.byte_offset = byte_offset;
    d.colormap = cm;
    d.vmin = vmin;
    d.vmax = vmax;
    d.flags = flags;
    return d;
}

CaliperViewInfo view_info(CaliperCore* core, const char* name, int* ok = nullptr) {
    CaliperViewInfo vi{};
    vi.struct_size = sizeof vi;
    const int r = caliper_core_view_info(core, name, &vi);
    if (ok) *ok = r;
    return vi;
}

std::vector<float> ramp_f32(int W, int H, bool reversed = false) {
    std::vector<float> v((size_t)W * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const float r = (float)x / (float)(W - 1);
            v[(size_t)y * W + x] = reversed ? 1.0f - r : r;
        }
    return v;
}

std::vector<uint8_t> map_ref(const std::vector<float>& v, int W, int H, int32_t cm,
                             float vmin, float vmax) {
    std::vector<uint8_t> out((size_t)W * H * 4);
    caliper_host::map_f32_to_rgba8(v.data(), W, H, caliper_host::colormap_lut(cm),
                                   vmin, vmax, out.data());
    return out;
}

int max_abs_diff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    if (a.size() != b.size()) return 256;
    int m = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const int d = a[i] > b[i] ? a[i] - b[i] : b[i] - a[i];
        if (d > m) m = d;
    }
    return m;
}

std::vector<uint8_t> view_readback(CaliperCore* core, const char* name, int W, int H) {
    std::vector<uint8_t> px((size_t)W * H * 4, 0);
    if (!caliper_core_view_readback(core, name, px.data(), px.size())) px.clear();
    return px;
}

}  // namespace

void check_device_shutdown(CaliperCore*& core, PanelDesc& view, CaliperTensor& cpu);
