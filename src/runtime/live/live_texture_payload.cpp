// The frame thread retains the tensor view and its outstanding device updates.
// A failed apply returns a reason and leaves the previous source available.
#include "runtime/live/live_texture_payload.h"

#include "caliper/embed.h"
#include "caliper/live_views.h"
#include "compute/device/device_adapter.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_views_state.h"
#include "runtime/renderer/host_renderer.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace caliper_live_views {

using caliper_embed_views::TensorView;

TensorView* find_v12(CaliperCore* core, const std::string& name) {
    for (auto& v : core->views)
        if (v.name == name) return &v;
    return nullptr;
}

bool TexturePayload::apply(CaliperCore* core, View& v, const CaliperLiveSnapshot& s,
                           std::string* why) {
    // Canonical row-major strides (validate() accepted any stride on a size-1
    // dim, which the v1.2 gate would refuse).
    CaliperTensor t = *s.data;
    t.struct_size = sizeof t;
    int64_t st = 1;
    for (int i = t.ndim - 1; i >= 0; --i) { t.strides[i] = st; st *= t.shape[i]; }
    CaliperViewDesc d{};
    d.struct_size = sizeof d;
    d.name = s.name;
    d.tensor = &t;
    d.byte_offset = s.data_offset;
    d.flags = ((s.flags & CALIPER_LIVE_APPLY_RAW) ? CALIPER_VIEW_FLAG_RAW : 0u) |
              ((s.flags & CALIPER_LIVE_APPLY_WAIT_GPU) ? CALIPER_VIEW_FLAG_WAIT_GPU : 0u);
    if (s.kind == CALIPER_LIVE_KIND_HEATMAP) {
        d.colormap = s.colormap;
        if (!v.range.resolve(s, &d.vmin, &d.vmax, why)) return false;
    } else {
        d.colormap = 0;
        d.vmin = 0.0f;
        d.vmax = 1.0f;
    }
    if (!caliper_core_view_tensor(core, &d)) {
        std::string e = core->last_error;
        const std::string pre = "view_tensor('" + v.name + "'): ";
        if (e.compare(0, pre.size(), pre) == 0) e = e.substr(pre.size());
        *why = e + " (embed v1.2 view_tensor)";
        return false;
    }
    owns_v12 = true;
    const TensorView* tv = find_v12(core, v.name);
    v.imported = tv && tv->imported;
    v.path = tv ? tv->path : "";
    v.count = 0;
    // Hover values: a copy of a CPU payload (the caller may free its bytes on
    // return), or the CPU view of a native buffer (NULL for private storage),
    // read only while the v1.2 view still imports this very buffer.
    tex_buf = nullptr;
    tex_cpu = nullptr;
    if (s.data->device == CALIPER_DEV_CPU) {
        // (H,W) f32 and (H,W,4) u8 are both H * W * 4 bytes (validate()); the
        // copy keeps its capacity between applies.
        const size_t bytes = (size_t)t.shape[0] * (size_t)t.shape[1] * 4u;
        const uint8_t* src = (const uint8_t*)s.data->data + s.data_offset;
        tex_copy.assign(src, src + bytes);
        tex_cpu = tex_copy.data();
    } else {
        tex_copy.clear();
        std::string reason;
        // Both mapped f32 and RGBA8 have four bytes per pixel.
        auto view = caliper::device::wrap(*s.data, s.data_offset, uint64_t(t.shape[0]) * t.shape[1] * 4, reason);
        if (view && view->host_pointer) {
            tex_buf = s.data->data;
            tex_cpu = static_cast<const uint8_t*>(view->host_pointer);
        }
    }
    // The device update was committed on the renderer's queue and not waited
    // on: keep a +1 handle on its command buffer until it retires (WAIT_GPU
    // already waited, and dropped the renderer's own reference).
    if (v.imported && !(s.flags & CALIPER_LIVE_APPLY_WAIT_GPU)) {
        if (void* h = core->renderer->device_update_retain_last()) pending.push_back(h);
    }
    return true;
}

void TexturePayload::poll(caliper_host::HostRenderer& r) {
    for (size_t i = 0; i < pending.size();) {
        if (r.device_update_is_done(pending[i])) {
            r.device_update_release(pending[i]);
            pending.erase(pending.begin() + (std::ptrdiff_t)i);
        } else {
            ++i;
        }
    }
}

void TexturePayload::release_handles(caliper_host::HostRenderer* r) {
    for (void* h : pending)
        if (r) r->device_update_release(h);
    pending.clear();
}

void TexturePayload::remove(CaliperCore* core, const std::string& name) {
    if (owns_v12 && find_v12(core, name)) caliper_core_view_remove(core, name.c_str());
    owns_v12 = false;
    tex_copy = {};
    tex_cpu = nullptr;
}

void TexturePayload::adopt_slot(void* slot, const uint8_t* pixels) {
    owns_v12 = true;
    tex_buf = slot;
    tex_cpu = pixels;
}

const uint8_t* TexturePayload::pixels(const caliper_embed_views::TensorView& view) const {
    if (tex_cpu == tex_copy.data() || (view.slot && view.slot.get() == tex_buf) ||
        (view.alloc && view.alloc_buf == tex_buf))
        return tex_cpu;
    return nullptr;
}

}  // namespace caliper_live_views
