// PointBuffers owns the imports, scene and payload state of a live points view.
// The frame thread holds the current payload and polls earlier GPU reads before
// it releases superseded payloads. Apply and staging report refusals through why.
#pragma once

#include "caliper/live_views.h"
#include "compute/device/external_memory.h"
#include "compute/gfx/gfx.h"
#include "runtime/live/live_points.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace caliper_live_views {

struct View;

// ---- points --------------------------------------------------------------
// One import of the graphics layer. An MTLBuffer is imported in place and shared
// by every payload of the view that lives in the same buffer up to the end of
// its window (a shm segment holds all slots of a view in one buffer; the window
// transport may use one buffer per slot); host memory is copied. Refcounted by
// the payloads that use it; released to the layer when the last one retires,
// and the layer frees it once the last frame that read it completed.
struct Import {
    void*    key = nullptr;       // the MTLBuffer of an in-place import (cache key); null for a copy
    caliper_gfx::Buffer buffer;   // the layer's buffer
    uint64_t bytes = 0;           // imported length, from byte 0 of the handle
    caliper_gfx::Route route = caliper_gfx::Route::Refused;
    const uint8_t* cpu = nullptr; // its CPU view at byte 0 (the layer's mapping), or null
    int      refs = 0;
    // A copy the layer maps nothing for (a browser): our own copy of the bytes, the CPU view hover reads.
    std::vector<uint8_t> host;
};

struct PointsPayload {
    Import*        pos = nullptr;
    uint64_t       pos_off = 0;
    Import*        aux = nullptr;
    uint64_t       aux_off = 0;
    const uint8_t* pos_cpu = nullptr;   // CPU view of the positions (NULL: no hover)
    const uint8_t* aux_cpu = nullptr;   // CPU view of aux (NULL: hover shows no value)
    uint64_t       n = 0;
    caliper_gfx::Serial last_draw = 0;  // the layer's submit of the last frame that drew it (0: none)
};

// What a points view draws through: the layer's backend, owned or the renderer's, and the scene.
// Without a backend the view shows `notice` instead.
struct PointsHolder {
    std::unique_ptr<caliper_gfx::Backend> gfx;   // owned; null when the view borrows the renderer's
    std::unique_ptr<PointsScene> scene;
    std::string notice;
    ~PointsHolder();
};

class PointBuffers {
public:
    const PointsPayload& current() const { return cur; }
    bool has_current() const { return have_cur; }
    int32_t dimensions() const { return dims; }
    int32_t labels() const { return label_count; }
    bool has_bounds() const { return has_bbox; }
    const float* bounds() const { return bbox; }
    const std::shared_ptr<PointsHolder>& holder() const { return points; }

    // The producer can reclaim superseded payloads after their draws complete.
    bool read_done() const { return retired.empty(); }
    void retire(const PointsPayload& p) { retired.push_back(p); }
    void drawn(caliper_gfx::Serial serial) { if (have_cur) cur.last_draw = serial; }

    bool apply(CaliperCore* core, View& v, const CaliperLiveSnapshot& s,
               const caliper::device::ExternalMemory* source, std::string* why);
    // Make the scene on first use. A backend refusal returns null and sets why if supplied.
    PointsScene* points_scene(CaliperCore* core, std::string* why);
    // Copy host bytes into a renderer allocation. Drop the payload to release the import.
    bool stage_host(CaliperCore* core, const std::string& name, const void* bytes, uint64_t len,
                    Import** out, const uint8_t** cpu, std::string* why);
    void release_imports(const PointsPayload& p);
    void drop_payload(PointsPayload& p);
    void poll();
    // Return the view's claims and scene before the renderer shuts down.
    void release(View& v);

    PointsLook look(uint32_t ground) const;
    static PointsArrays arrays(const PointsPayload& p);

private:
    void unref_import(Import* im);
    bool bind_buffer(CaliperCore* core, const std::string& name, const CaliperTensor& t,
                     uint64_t off, uint64_t bytes, const char* what, Import** out,
                     uint64_t* out_off, const uint8_t** out_cpu, std::string* why,
                     const caliper::device::ExternalMemory* source = nullptr);

    std::shared_ptr<PointsHolder> points;     // its scene and the layer it draws through
    std::vector<std::unique_ptr<Import>> imports;
    PointsPayload cur;
    bool        have_cur = false;
    std::vector<PointsPayload> retired;       // superseded, last frame still in flight
    int32_t     dims = 3, label_count = 0, colormap = 0;
    float       pvmin = 0.0f, pvmax = 1.0f;
    uint32_t    lut[256] = {};
    bool        has_bbox = false;
    float       bbox[6] = {};                 // xmin,xmax,ymin,ymax,zmin,zmax (stats)
};

}  // namespace caliper_live_views
