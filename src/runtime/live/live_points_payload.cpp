// PointBuffers binds live points samples to the graphics layer on the frame thread.
// It owns host copies and imported buffer claims. Apply and staging return false
// with a reason when they fail. Poll never waits. Apply waits only for WAIT_GPU.
#include "runtime/live/live_points_payload.h"

#include "compute/device/device_adapter.h"
#include "runtime/embed/render_stats.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/live/live_views_state.h"
#include "runtime/scene/scene.h"
#include "runtime/tensor_bridge/tensor_bridge.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <thread>
#include <utility>

namespace caliper_live_views {

namespace {

// The path label of a points payload from the route its import took: "points-imported" in place,
// "points-cpu-staged" for a copy of host memory, as the old view named them.
const char* points_path(caliper_gfx::Route r) {
    switch (r) {
        case caliper_gfx::Route::InPlace: return "points-imported";
        case caliper_gfx::Route::CopiedFromHost: return "points-cpu-staged";
        case caliper_gfx::Route::CopiedOnGpu: return "points-gpu-copied";
        case caliper_gfx::Route::Refused: break;
    }
    return "points-refused";
}

}  // namespace

PointsHolder::~PointsHolder() {
    scene.reset();   // its targets and resources go back to the layer before the layer goes
    gfx.reset();
}

void PointBuffers::unref_import(Import* im) {
    if (!im || --im->refs > 0) return;
    if (points && points->scene && im->buffer) points->scene->gfx().release(im->buffer);
    imports.erase(std::remove_if(imports.begin(), imports.end(),
                                   [&](const std::unique_ptr<Import>& p) { return p.get() == im; }),
                    imports.end());
}

void PointBuffers::drop_payload(PointsPayload& p) {
    unref_import(p.pos);
    unref_import(p.aux);
    p = PointsPayload{};
}

PointsScene* PointBuffers::points_scene(CaliperCore* core, std::string* why) {
    if (!points) {
        auto h = std::make_shared<PointsHolder>();
        caliper_gfx::Backend* g = nullptr;
        const caliper_gfx::ProgramDesc* programs = nullptr;
        if (open_layer(core, "points", &h->gfx, &g, &programs, &h->notice)) {
            h->scene = std::make_unique<PointsScene>(*g, programs);
            std::string err;
            if (!h->scene->init(&err)) {
                h->scene.reset();
                h->gfx.reset();
                h->notice = "the points view could not start: " + err;
            }
        }
        points = std::move(h);
    }
    if (!points->scene && why) *why = "points: " + points->notice;
    return points->scene.get();
}

// Positions and labels share one source allocation. Retain one native
// import up to the last byte in use. Copy only the requested host window.
bool PointBuffers::bind_buffer(CaliperCore* core, const std::string& name, const CaliperTensor& t,
                               uint64_t off, uint64_t bytes, const char* what, Import** out,
                               uint64_t* out_off, const uint8_t** out_cpu, std::string* why,
                               const caliper::device::ExternalMemory* source) {
    PointsScene* sc = points_scene(core, why);
    if (!sc) return false;
    caliper_gfx::Backend& g = sc->gfx();
    using namespace caliper::device;
    ExternalMemory e;
    if (source) {
        e = *source;
        if (off > e.size || bytes > e.size - off) {
            *why = std::string(what) + " exceeds the snapshot allocation";
            return false;
        }
    } else {
        // The C service lends a tensor without an allocation descriptor.
        auto view = wrap(t, off, bytes, *why);
        if (!view) return false;
        e = std::move(view->memory);
        off = view->offset;  // a host view already points at the requested byte
    }
    const bool cacheable = e.kind != ExternalKind::HostMemory && !e.transient;
    const uint64_t end = cacheable ? off + bytes : bytes;
    if (cacheable) {
        for (auto& p : imports)
            if (p->key == e.handle && p->bytes >= end) {
                ++p->refs;
                *out = p.get();
                *out_off = off;
                *out_cpu = p->cpu ? p->cpu + off : nullptr;
                return true;
            }
    } else {
        e.handle = static_cast<uint8_t*>(e.handle) + off;
        e.transient = true;  // the producer can reuse the slot after release
    }
    e.size = end;
    // kCopySrc: the points view copies a payload that the CPU cannot read into textures and reads it
    // back for points@1's resource (live_points.h).
    e.usage = caliper_gfx::kVertex | caliper_gfx::kCopySrc;
    e.label = what;
    const caliper_gfx::ImportResult r = g.import_buffer(e);
    if (!r.buffer) {
        *why = std::string(what) + ": window [" + std::to_string(off) + ", " + std::to_string(off + bytes) + ") of the " +
               (cacheable ? "buffer" : "host memory") + " cannot be imported: " + r.reason;
        return false;
    }
    if (r.bytes_copied) caliper_stats::note_copy(core, name, r.bytes_copied);   // the layer's copy of host bytes
    auto p = std::make_unique<Import>();
    p->key = cacheable ? e.handle : nullptr;
    p->buffer = r.buffer;
    p->bytes = end;
    p->route = r.route;
    p->refs = 1;
    p->cpu = static_cast<const uint8_t*>(g.mapped(r.buffer));
    if (!p->cpu && !cacheable) {   // the layer maps nothing here (a browser): our own copy for hover
        p->host.assign(static_cast<const uint8_t*>(e.handle), static_cast<const uint8_t*>(e.handle) + bytes);
        p->cpu = p->host.data();
    }
    *out = p.get();
    *out_off = cacheable ? off : 0;
    *out_cpu = p->cpu ? p->cpu + *out_off : nullptr;
    imports.push_back(std::move(p));
    return true;
}

bool PointBuffers::apply(CaliperCore* core, View& v, const CaliperLiveSnapshot& s,
                         const caliper::device::ExternalMemory* source, std::string* why) {
    const CaliperTensor& d = *s.data;
    const uint64_t n = (uint64_t)d.shape[0];
    const bool has_aux = s.aux != nullptr;
    const bool categorical = has_aux && s.label_count > 0;

    // Mapping first (pure validation), so a refusal acquires nothing.
    float lo = 0.0f, hi = 255.0f;
    if (has_aux && !categorical && !v.range.resolve(s, &lo, &hi, why)) return false;

    PointsPayload p;
    p.n = n;
    if (!bind_buffer(core, v.name, d, s.data_offset, n * 12u, "positions", &p.pos, &p.pos_off,
                     &p.pos_cpu, why, source)) {
        return false;
    }
    if (has_aux && !bind_buffer(core, v.name, *s.aux, s.aux_offset, n * 4u, "aux", &p.aux,
                                &p.aux_off, &p.aux_cpu, why, source)) {
        drop_payload(p);
        return false;
    }

    // Commit: the current payload becomes superseded (still claimed until the
    // last frame that drew it retires); the new one is drawn from the next frame.
    if (have_cur) retired.push_back(cur);
    const bool first = !have_cur;
    cur = p;
    have_cur = true;
    if (dims != s.points_dims) v.fit_pending = true;   // 2-D <-> 3-D: new camera model
    if (!v.selected.empty() && v.selected.size() != n) {
        // Another sample size: the indices no longer name the same points.
        v.selected.clear();
        v.sel_count = 0;
        ++v.sel_version;
    }
    dims = s.points_dims;
    label_count = has_aux ? s.label_count : 0;
    colormap = s.colormap;
    if (categorical) {
        // Label L (an integer 0..255 stored as f32) maps through the shader's
        // idx = (uint)(clamp((L - 0) / (255 - 0), 0, 1) * 255 + 0.5) == L
        // exactly (the f32 error of L/255*255 is far below 0.5), and LUT entry
        // L holds palette colour L mod 16. Labels above 255 clamp to entry 255.
        for (int i = 0; i < 256; ++i) lut[i] = kPalette[i % 16];
        pvmin = 0.0f;
        pvmax = 255.0f;
    } else if (has_aux) {
        std::memcpy(lut, caliper_host::colormap_lut(s.colormap), sizeof lut);
        pvmin = lo;
        pvmax = hi;
    }
    if (s.stats && s.stats_count >= 8) {
        bool fin = true;
        for (int i = 0; i < 6; ++i) fin = fin && std::isfinite(s.stats[2 + i]);
        if (fin) {
            std::memcpy(bbox, s.stats + 2, sizeof bbox);
            if (!has_bbox) v.fit_pending = true;   // first bbox seen: fit to it
            has_bbox = true;
        }
    }
    if (first) v.fit_pending = true;
    v.dirty = true;
    v.hover_dirty = true;
    v.count = (int64_t)n;
    // The label and the flag come from the route the layer took, never from the tensor's device.
    v.imported = p.pos->route == caliper_gfx::Route::InPlace;
    v.path = points_path(p.pos->route);
    v.content_dirty = true;

    poll_handles(core, v);   // a superseded payload that was never drawn retires now
    if (s.flags & CALIPER_LIVE_APPLY_WAIT_GPU) {
        // WAIT_GPU promises retirement of every earlier draw, regardless of GPU load.
        while (!retired.empty()) {
            std::this_thread::yield();
            poll_handles(core, v);
        }
    }
    return true;
}

bool PointBuffers::stage_host(CaliperCore* core, const std::string& name, const void* bytes,
                              uint64_t len, Import** out, const uint8_t** cpu, std::string* why) {
    CaliperTensor t{};
    t.struct_size = sizeof t;
    t.device = CALIPER_DEV_CPU;
    t.data = const_cast<void*>(bytes);
    uint64_t off = 0;
    return bind_buffer(core, name, t, 0, len, "selection", out, &off, cpu, why);
}

void PointBuffers::poll() {
    caliper_gfx::Backend* g = points && points->scene ? &points->scene->gfx() : nullptr;
    for (size_t i = 0; i < retired.size();) {
        if (retired[i].last_draw == 0 || !g || g->completed(retired[i].last_draw)) {   // never drawn = done
            PointsPayload p = retired[i];
            retired.erase(retired.begin() + (std::ptrdiff_t)i);
            drop_payload(p);
        } else {
            ++i;
        }
    }
}

void PointBuffers::release(View& v) {
    if (have_cur) drop_payload(cur);
    have_cur = false;
    if (v.have_sel_draw) drop_payload(v.sel_draw);
    v.have_sel_draw = false;
    for (auto& p : retired) drop_payload(p);
    retired.clear();
    for (auto& im : imports)   // empty unless a payload leaked a ref
        if (points && points->scene && im->buffer) points->scene->gfx().release(im->buffer);
    imports.clear();
    points.reset();   // the scene's targets go back to the layer, then the layer
}

// The look of the view's points for the scene: its colour source, range, box and size.
PointsLook PointBuffers::look(uint32_t ground) const {
    PointsLook l;
    l.dims = dims;
    l.colour = !cur.aux ? PointsColour::Flat : label_count > 0 ? PointsColour::Classes : PointsColour::Values;
    l.colormap = colormap;
    l.vmin = pvmin;
    l.vmax = pvmax;
    l.has_bbox = has_bbox;
    std::memcpy(l.bbox, bbox, sizeof l.bbox);
    l.size_px = caliper_scene::default_point_size(cur.n);
    l.ground = ground;
    return l;
}

PointsArrays PointBuffers::arrays(const PointsPayload& p) {
    PointsArrays a;
    a.pos = p.pos ? p.pos->buffer : caliper_gfx::Buffer{};
    a.pos_offset = p.pos_off;
    a.pos_cpu = p.pos_cpu;
    a.aux = p.aux ? p.aux->buffer : caliper_gfx::Buffer{};
    a.aux_offset = p.aux_off;
    a.aux_cpu = p.aux_cpu;
    a.count = p.n;
    return a;
}

}  // namespace caliper_live_views
