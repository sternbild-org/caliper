// Publish a phase of the strip for the current frame.
#include "heartbeat_panel.h"

#include "compute/device/device_adapter.h"
#include <caliper/tensor.h>

#include <cstddef>

namespace caliper_py {

bool HeartbeatPanel::update(CaliperCore* core, uint64_t frames_seen) {
    constexpr int W = 1024, H = 8;   // wide enough for the info line (updates = frames)
    if (pixels_.empty()) pixels_.resize((size_t)W * H);
    const uint64_t f = frames_seen * 4;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            pixels_[(size_t)y * W + x] = (float)((x + f) % W) / (float)(W - 1);
    CaliperTensor t{};
    t.struct_size = sizeof t;
    t.dtype = CALIPER_DT_F32;
    t.device = caliper::device::host_kind;
    t.ndim = 2;
    t.shape[0] = H; t.shape[1] = W;
    t.strides[0] = W; t.strides[1] = 1;
    t.data = pixels_.data();
    CaliperViewDesc d{};
    d.struct_size = sizeof d;
    d.name = kHeartbeatView;
    d.tensor = &t;
    d.colormap = 0;
    d.vmin = 0.0f;
    d.vmax = 1.0f;
    return caliper_core_view_tensor(core, &d) != 0;
}

}  // namespace caliper_py
