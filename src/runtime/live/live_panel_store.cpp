// The panel store implements the C entry points in caliper/live_views.h.
// The frame thread applies snapshots and releases the core's panel resources.
// If a core refuses a snapshot, apply returns zero and sets its last error.
//
// ONE VIEW LAYER, TRANSPORT-BLIND. Both transports (the shm session of another
// process, the in-process window's caliper-made shared MTLBuffers) end in
// caliper_core_live_apply on the frame thread. Nothing here waits on the GPU
// unless CALIPER_LIVE_APPLY_WAIT_GPU asks (tests): every completion question is
// a status poll of a retained command buffer.
//
// SLOT-CLAIM RULE PER KIND (what read_done() answers; 1 = the transport may
// rewrite every slot this view was given, except as noted):
//   HEATMAP / IMAGE  the colormap/blit kernel of each apply reads the payload
//                    once, into the view's own texture. read_done = 1 once the
//                    device update of EVERY apply so far has completed. The hover
//                    still reads the payload that the view shows, thus a transport
//                    keeps its claim on that one (live_core.cpp, sdk/python/src/_native.mm).
//                    CPU payloads are copied at apply (always 1).
//   POINTS           the current payload is re-read by the GPU whenever the
//                    view redraws, so it stays claimed for as long as it is
//                    current. read_done = 1 once the last frame that drew any
//                    SUPERSEDED payload has completed in the graphics layer
//                    (their imports are released then). A CPU payload is copied
//                    by the layer at apply and is free at once.
//   SERIES/HISTOGRAM copied at apply; always 1.
#include "caliper/live_views.h"

#include "runtime/embed/embed_core.h"
#include "runtime/embed/render_stats.h"   // copy counters
#include "protocol/env_gen.h"
#include "runtime/live/live_points.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/live/live_panel_store.h"
#include "runtime/live/live_snapshot_check.h"
#include "runtime/renderer/host_renderer.h"

#include "compute/device/external_memory.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

using caliper_embed_views::TensorView;
using caliper_host::HostRenderer;

namespace caliper_live_views {

namespace {

bool texture_kind(int32_t k) {
    return k == CALIPER_LIVE_KIND_HEATMAP || k == CALIPER_LIVE_KIND_IMAGE;
}

CaliperLiveViewsState* state(CaliperCore* core) {
    if (!core->live_views) core->live_views = new CaliperLiveViewsState();
    return core->live_views;
}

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

// Keeps the view's settings (its up mode and scale bar option) under its name, before it goes;
// scene_open gives them back to a scene view of that name.
void scene_remember(CaliperCore* core, const View& v) {
    const SceneView* sv = scene_view(v);
    if (!core || !sv || !core->live_views) return;
    const SceneView::Settings s = sv->settings();
    core->live_views->scene_settings[v.name] = SceneSettings{s.up_chosen, uint8_t(s.up), s.scale_bar};
}

// ---- releases ------------------------------------------------------------
// Every GPU resource and handle of a view (telemetry and placement stay).
void release_typed(CaliperCore* core, View& v) {
    if (v.scene) scene_remember(core, v);   // its up mode and scale bar option, for when it opens again
    v.scene.reset();   // a scene view's buffers and targets go back to its layer, then the layer
    v.texture.release_handles(core->renderer.get());
    v.buffers.release(v);
    v.tex_w = v.tex_h = 0;
    v.texture.remove(core, v.name);
    v.numeric.clear();
    v.xs.clear();
    v.ys.clear();
}

void erase_view(CaliperCore* core, CaliperLiveViewsState* S, View* v) {
    release_typed(core, *v);
    S->views.erase(std::remove_if(S->views.begin(), S->views.end(),
                                  [&](const std::unique_ptr<View>& p) { return p.get() == v; }),
                   S->views.end());
}

double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

}  // namespace

// ---- shared with live_views_draw.cpp -----------------------------------
// A plot's axes follow the data (fit every frame) until a pan or a wheel
// over the plot, as the browser element's series does; a double click
// follows again. The page hears every change, for its header toggle.
void View::set_follow(const EventSink& sink, bool on) {
    if (follow == on) return;
    follow = on;
    emit(sink, name, "toggle", Detail().text("name", "follow").flag("on", on).str());
}

void View::toggle_plot_tool(const EventSink& sink, Tool tool) {
    if (tool == kToolLog) {
        log_y = !log_y;
        fit_once = true;
        emit(sink, name, "toggle", Detail().text("name", "log").flag("on", log_y).str());
    } else if (tool == kToolFollow) {
        set_follow(sink, !follow);
        if (follow) fit_once = true;
    }
}

void View::record_points(uint64_t n, caliper_gfx::Route route) {
    count = (int64_t)n;
    // The label and the flag come from the route the layer took, never from the tensor's device.
    imported = route == caliper_gfx::Route::InPlace;
    path = points_path(route);
}

void View::record_texture(const TensorView* tv) {
    imported = tv && tv->imported;
    path = tv ? tv->path : "";
    count = 0;
}

void View::record_slot(const TensorView& image, const caliper_live::Snapshot& s, float low, float high) {
    imported = true;
    path = image.path;
    range.set_slot(low, high);
    step = s.step;
    stamp_ns = s.stamp_ns;
    count_update(s.seq);
}

View& store_panel(CaliperCore* core, std::unique_ptr<View> panel) {
    auto& views = state(core)->views;
    for (auto& old : views) {
        if (old->name != panel->name) continue;
        panel->inherit_placement(*old);
        panel->keep_window(*old);
        // A successful texture apply already owns the tensor view of this name.
        if (panel->texture.owns_view()) old->texture.disown();
        release_typed(core, *old);
        old = std::move(panel);
        return *old;
    }
    views.push_back(std::move(panel));
    return *views.back();
}

View* find(CaliperCore* core, const char* name) {
    if (!core->live_views || !name) return nullptr;
    for (auto& v : core->live_views->views)
        if (v->name == name) return v.get();
    return nullptr;
}

void set_event_sink(CaliperCore* core, EventSink sink) {
    if (core) state(core)->events = std::move(sink);
}

void set_look(CaliperCore* core, const Look& look) {
    if (core) state(core)->look = look;
}

void set_under_header(CaliperCore* core, std::function<float(View&, float)> fn) {
    if (core) state(core)->under_header = std::move(fn);
}

void set_stream_state(CaliperCore* core, int stream) {
    if (core && core->live_views) core->live_views->stream = stream;
}

bool views_debug(const CaliperCore* core) {
    static const bool env = [] {
        const char* e = std::getenv(caliper_env::kViewsDebug);
        return e && std::strcmp(e, "1") == 0;
    }();
    return env || (core && core->views_debug);
}

bool set_toggle(CaliperCore* core, const char* name, const char* toggle, bool on) {
    View* v = core ? find(core, name) : nullptr;
    if (!v || !toggle) return false;
    const bool plot = v->kind == CALIPER_LIVE_KIND_SERIES || v->kind == CALIPER_LIVE_KIND_HISTOGRAM;
    if (std::strcmp(toggle, "follow") == 0 && plot) {
        v->follow = on;
    } else if (std::strcmp(toggle, "log") == 0 && plot) {
        v->log_y = on;
        v->fit_once = true;   // a new scale: fit y once, as the browser views do
    } else if (std::strcmp(toggle, "rotate") == 0 && v->kind == CALIPER_LIVE_KIND_POINTS) {
        v->panel.set_rotation(on);
    } else if (std::strcmp(toggle, "depth") == 0 && v->kind == CALIPER_LIVE_KIND_POINTS) {
        v->panel.set_depth(on);
    } else {
        return false;
    }
    return true;
}

bool set_link(CaliperCore* core, const char* name, const char* axis, std::vector<int64_t> items) {
    View* v = core ? find(core, name) : nullptr;
    if (!v) return false;
    // Clear the linked selection only when the points lose their link.
    if (v->link.set(axis, std::move(items))) v->point_selection.clear();
    v->panel.redraw();
    return true;
}

bool set_payload_map(CaliperCore* core, const char* name, const caliper_live::PayloadMap& map) {
    View* v = core ? find(core, name) : nullptr;
    if (!v) return false;
    v->map = map;
    return true;
}

bool audio_apply(CaliperCore* core, const std::string& name, const caliper_live::Snapshot& snap,
                 std::string* why) {
    auto afail = [&](const std::string& w) {
        if (why) *why = w;
        return false;
    };
    if (!core) return afail("audio_apply: null core");
    if (name.empty()) return afail("audio_apply: name must be non-empty");
    if (!AudioPayload::validate(snap, why)) return false;

    const auto t0 = std::chrono::steady_clock::now();
    CaliperLiveViewsState* S = state(core);
    View* v = find(core, name.c_str());
    if (S->paused) {
        if (!v) v = &store_panel(core, std::make_unique<View>(name, kKindAudio));
        ++v->dropped;
        return true;
    }

    std::unique_ptr<View> fresh;
    View* target = v;
    if (!v || v->kind != kKindAudio) {
        fresh = std::make_unique<View>(name, kKindAudio);
        target = fresh.get();
    }

    target->audio.assign(snap);
    target->count = target->audio.frames();
    target->path = "cpu-read";
    target->imported = false;

    caliper_stats::begin_update(core, name);
    caliper_stats::note_copy(core, name, target->audio.samples().size() * sizeof(float));

    View& t = fresh ? store_panel(core, std::move(fresh)) : *v;
    if (t.creates == 0) t.creates = 1;
    t.count_update(snap.seq);
    t.stamp_ns = snap.stamp_ns;
    t.step = snap.step;
    const uint64_t now = now_ns();
    t.latency_ms = (snap.stamp_ns && now > snap.stamp_ns) ? (double)(now - snap.stamp_ns) * 1e-6 : 0.0;
    t.last_apply_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

void poll_handles(CaliperCore* core, View& v) {
    HostRenderer* r = core->renderer.get();
    if (!r) return;
    v.texture.poll(*r);
    v.buffers.poll();
}

}  // namespace caliper_live_views

using namespace caliper_live_views;

// ===========================================================================
// C ABI
// ===========================================================================
extern "C" int caliper_core_live_apply(CaliperCore* core, const CaliperLiveSnapshot* snap) {
    return caliper_live_views::apply(core, snap, nullptr);
}

int caliper_live_views::apply(CaliperCore* core, const CaliperLiveSnapshot* snap,
                              const caliper::device::ExternalMemory* source) {
    if (!core) return 0;
    const auto t0 = std::chrono::steady_clock::now();
    if (!snap || snap->struct_size < sizeof(CaliperLiveSnapshot)) {
        core->fail("live_apply: null/short CaliperLiveSnapshot (struct_size " +
                   std::to_string(snap ? snap->struct_size : 0) + " < " +
                   std::to_string(sizeof(CaliperLiveSnapshot)) + ")");
        return 0;
    }
    if (!snap->name || !snap->name[0]) {
        core->fail("live_apply: name must be a non-empty string");
        return 0;
    }
    const CaliperLiveSnapshot& s = *snap;
    const std::string name = s.name;
    auto lfail = [&](const std::string& why) {
        core->fail("live_apply('" + name + "'): " + why);
        return 0;
    };
    if (!core->canvas_ready || !core->renderer)
        return lfail("attach a canvas first (the renderer's device exists only after attach_canvas)");
    std::string why;
    if (!validate(core, s, &why)) return lfail(why);

    CaliperLiveViewsState* S = state(core);
    View* v = find(core, name.c_str());
    if (!texture_kind(s.kind) && (!v || !v->texture.owns_view()) && find_v12(core, name))
        return lfail("the name is taken by an embed v1.2 view (caliper.show); remove it or "
                     "pick another name");

    if (S->paused) {
        // Display frozen: accept, count, drop. The view keeps what it shows, and an attached session
        // (live_core.cpp) keeps the claim on it.
        if (!v) v = &store_panel(core, std::make_unique<View>(name, s.kind));
        ++v->dropped;
        return 1;
    }

    // A new view, or a kind change between non-texture kinds, is built in a
    // fresh record and swapped in only on success (a failed first apply leaves
    // no view; a failed update keeps the previous one). heatmap <-> image stays
    // in place: the v1.2 view handles that dtype change itself.
    std::unique_ptr<View> fresh;
    View* target = v;
    if (!v || (v->kind != s.kind && !(texture_kind(v->kind) && texture_kind(s.kind)))) {
        fresh = std::make_unique<View>(name, s.kind);
        target = fresh.get();
    } else if (v->kind != s.kind) {
        v->kind = s.kind;   // heatmap <-> image
    }

    // Copy counters (embed/render_stats.h): this apply's copies are the view's
    // `last`; a heatmap or image counts in its v1.2 view_tensor call (same name).
    caliper_stats::begin_update(core, name);
    bool ok = false;
    switch (s.kind) {
        case CALIPER_LIVE_KIND_HEATMAP:
        case CALIPER_LIVE_KIND_IMAGE:     ok = target->texture.apply(core, *target, s, &why); break;
        case CALIPER_LIVE_KIND_POINTS:    ok = target->buffers.apply(core, *target, s, source, &why); break;
        case CALIPER_LIVE_KIND_SERIES:    ok = target->numeric.apply_series(s, &why); break;
        case CALIPER_LIVE_KIND_HISTOGRAM: ok = target->numeric.apply_histogram(s, &why); break;
    }
    // Series and histogram values are copied into the view at apply (path "cpu-read").
    if (ok && (s.kind == CALIPER_LIVE_KIND_SERIES || s.kind == CALIPER_LIVE_KIND_HISTOGRAM)) {
        target->count = (int64_t)target->numeric.samples().size();
        target->path = "cpu-read";
        target->imported = false;
        target->draw_dirty = true;
        caliper_stats::note_copy(core, name, (uint64_t)target->numeric.samples().size() * sizeof(float));
    }
    if (!ok) {
        if (fresh) {
            // Don't let the fresh record's release remove a v1.2 view the old
            // record still owns (texture apply failed before adopting it).
            if (v && v->texture.owns_view()) fresh->texture.disown();
            release_typed(core, *fresh);
        }
        return lfail(why);
    }

    View& t = fresh ? store_panel(core, std::move(fresh)) : *v;
    if (!texture_kind(t.kind) && t.creates == 0 && t.kind != CALIPER_LIVE_KIND_POINTS) t.creates = 1;
    t.count_update(s.seq);
    t.stamp_ns = s.stamp_ns;
    t.step = (s.flags & CALIPER_LIVE_APPLY_HAS_STEP) ? s.step : INT64_MIN;
    if (t.numeric.axis()) t.step = t.numeric.axis()->steps.back();
    const uint64_t now = now_ns();
    t.latency_ms = (s.stamp_ns && now > s.stamp_ns) ? (double)(now - s.stamp_ns) * 1e-6 : 0.0;
    t.latency_relative = (s.flags & CALIPER_LIVE_APPLY_STAMP_RELATIVE) != 0;
    t.last_apply_ms = ms_since(t0);
    return 1;
}

extern "C" int caliper_core_live_view_remove(CaliperCore* core, const char* name) {
    if (!core) return 0;
    View* v = find(core, name);
    if (!v) {
        core->fail(std::string("live_view_remove: no live view named '") + (name ? name : "") + "'");
        return 0;
    }
    erase_view(core, core->live_views, v);
    return 1;
}

extern "C" int caliper_core_live_view_count(CaliperCore* core) {
    return (core && core->live_views) ? (int)core->live_views->views.size() : 0;
}

extern "C" int caliper_core_live_view_info(CaliperCore* core, const char* name,
                                           CaliperLiveViewInfo* out) {
    if (!core) return 0;
    if (!name || !out || out->struct_size < sizeof(CaliperLiveViewInfo)) {
        core->fail("live_view_info: null name or null/short CaliperLiveViewInfo");
        return 0;
    }
    View* v = find(core, name);
    if (!v) {
        core->fail(std::string("live_view_info: no live view named '") + name + "'");
        return 0;
    }
    poll_handles(core, *v);
    const size_t sz = out->struct_size;
    std::memset(out, 0, sizeof(CaliperLiveViewInfo));
    out->struct_size = sz;
    out->kind = v->kind;
    out->path = v->path.c_str();
    out->updates = v->updates;
    out->creates = v->creates;
    out->dropped = v->dropped;
    out->seq = v->seq;
    out->stamp_ns = v->stamp_ns;
    out->last_apply_ms = v->last_apply_ms;
    out->latency_ms = v->latency_ms;
    out->imported = v->imported ? 1 : 0;
    out->read_done = (v->texture.read_done() && v->buffers.read_done()) ? 1 : 0;
    out->count = v->count;
    out->step = v->step;
    if (texture_kind(v->kind)) {
        if (const TensorView* tv = find_v12(core, v->name)) {
            out->width = tv->w;
            out->height = tv->h;
            out->creates = tv->creates;
        }
    } else if (v->kind == CALIPER_LIVE_KIND_POINTS) {
        out->width = v->tex_w;
        out->height = v->tex_h;
    } else if (v->kind == kKindScene) {
        if (const SceneView* sv = scene_view(*v)) {
            out->width = (int32_t)sv->width();
            out->height = (int32_t)sv->height();
            out->creates = sv->target_creates();
            out->count = (int64_t)sv->counts().items;
        }
    }
    return 1;
}

extern "C" int caliper_core_live_view_read_done(CaliperCore* core, const char* name) {
    if (!core || !name) return 1;
    View* v = find(core, name);
    if (!v) return 1;
    poll_handles(core, *v);
    return (v->texture.read_done() && v->buffers.read_done()) ? 1 : 0;
}

extern "C" int caliper_core_live_view_readback(CaliperCore* core, const char* name, void* buf,
                                               size_t buf_bytes) {
    if (!core) return 0;
    if (!name || !buf) {
        core->fail("live_view_readback: null name/buffer");
        return 0;
    }
    View* v = find(core, name);
    if (!v) {
        core->fail(std::string("live_view_readback: no live view named '") + name + "'");
        return 0;
    }
    if (texture_kind(v->kind)) {
        if (!find_v12(core, v->name)) {
            core->fail(std::string("live_view_readback('") + name + "'): no pixels yet (nothing applied while unpaused)");
            return 0;
        }
        return caliper_core_view_readback(core, name, buf, buf_bytes);
    }
    if (v->kind == kKindScene) {
        SceneView* sv = scene_view(*v);
        std::vector<uint8_t> px;
        std::string why;
        if (!sv || !sv->read_pixels(&px, &why)) {
            core->fail(std::string("live_view_readback('") + name + "'): " +
                       (sv ? why : std::string("the scene view draws nothing here")));
            return 0;
        }
        if (buf_bytes < px.size()) {
            core->fail("live_view_readback: buffer too small (need " + std::to_string(px.size()) + " bytes)");
            return 0;
        }
        std::memcpy(buf, px.data(), px.size());
        return 1;
    }
    if (v->kind != CALIPER_LIVE_KIND_POINTS) {
        const std::string why = v->kind == kKindAudio
            ? "an audio view has no texture"
            : std::string("a ") + caliper_live_views::kind_name(v->kind) + " view has no texture; use caliper_core_live_view_values";
        core->fail(std::string("live_view_readback('") + name + "'): " + why);
        return 0;
    }
    const auto& holder = v->buffers.holder();
    PointsScene* ps = holder ? holder->scene.get() : nullptr;
    if (!ps || !ps->has_target()) {
        core->fail(std::string("live_view_readback('") + name +
                   "'): no render target yet (run a frame after the first apply)");
        return 0;
    }
    const size_t need = (size_t)ps->width() * (size_t)ps->height() * 4;
    if (buf_bytes < need) {
        core->fail("live_view_readback: buffer too small (need " + std::to_string(need) + " bytes)");
        return 0;
    }
    std::vector<uint8_t> px;
    std::string why;
    if (!ps->read_pixels(&px, &why) || px.size() != need) {
        core->fail("live_view_readback: " + why);
        return 0;
    }
    std::memcpy(buf, px.data(), need);
    return 1;
}

extern "C" int caliper_core_live_view_values(CaliperCore* core, const char* name, float* out,
                                             size_t cap, size_t* count) {
    if (!core) return 0;
    if (!name || (!out && cap > 0)) {
        core->fail("live_view_values: null name, or null out with cap > 0");
        return 0;
    }
    View* v = find(core, name);
    if (!v) {
        core->fail(std::string("live_view_values: no live view named '") + name + "'");
        return 0;
    }
    if (v->kind != CALIPER_LIVE_KIND_SERIES && v->kind != CALIPER_LIVE_KIND_HISTOGRAM) {
        core->fail(std::string("live_view_values('") + name + "'): a " + caliper_live_views::kind_name(v->kind) +
                   " view holds no values (series and histogram only)");
        return 0;
    }
    const size_t n = v->numeric.samples().size();
    if (out && cap) std::memcpy(out, v->numeric.samples().data(), std::min(cap, n) * sizeof(float));
    if (count) *count = n;
    return 1;
}

extern "C" void caliper_core_live_set_paused(CaliperCore* core, int paused) {
    if (core) state(core)->paused = paused != 0;
}

extern "C" int caliper_core_live_paused(CaliperCore* core) {
    return (core && core->live_views && core->live_views->paused) ? 1 : 0;
}

// ===========================================================================
// embed_core.cpp hooks
// ===========================================================================
void caliper_live_views_frame(CaliperCore* core) {
    if (!core || !core->live_views) return;
    CaliperLiveViewsState* S = core->live_views;
    for (auto& v : S->views) {
        poll_handles(core, *v);
        draw_view(core, S, *v);
    }
}

// Called by caliper_core_shutdown BEFORE the v1.2 views are destroyed and
// while the renderer is alive: every typed resource goes back through it.
void caliper_live_views_shutdown(CaliperCore* core) {
    if (!core || !core->live_views) return;
    for (auto& v : core->live_views->views) release_typed(core, *v);
    delete core->live_views;
    core->live_views = nullptr;
}
