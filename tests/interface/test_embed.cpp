// caliper_embed_tests — the embed C ABI (caliper/embed.h) battery (R4 L2a).
//
// Drives the ABI the way an embedder would: create an OFFSCREEN core, load the
// hello_world fixture instrument, pump frames, read the composited pixels back, and shut
// down clean — plus the refusal gates (second live core, frame/event before a
// canvas, double attach) that must fail HONESTLY, never crash.
//
// One CaliperCore per process (v0), so every case pairs create with shutdown.
// The cases that attach a canvas are the doctest suite `gpu`, with an entry of
// their own. They skip when the machine has no device (offscreen attach fails):
// counted and reported as Skipped, a failure under CALIPER_REQUIRE_GPU=1
// (../support/gpu_skip.h), mirroring the gfx suite.
#define DOCTEST_CONFIG_IMPLEMENT
#include "embed_fixture.h"
#include "platform/embed_host.h"
#include "protocol/platform/process.h"
#include "../support/core_owner.h"
#include "../support/scoped_env.h"
#include <caliper/live.h>
#include <caliper/live_views.h>
namespace {

// Capture C-level stderr for a scope, then restore fd 2. The caliper.log.v1
// sink writes instrument log lines ("hello_world.on_init" / "hello_world.on_cleanup") to stderr
// via fprintf in v0 (embedding.md caveat), so this is how a host-side test
// observes an instrument's lifecycle hooks firing through the ABI. Keep the capture
// window tight around the load calls so a failing CHECK's text still reaches the
// real console.
class StderrTap {
public:
    StderrTap() {
        path_ = caliper_test::unique_temp_path("embed_stderr_tap").string() + ".txt";
        std::fflush(stderr);
        saved_fd_ = caliper_test::save_stderr();
        std::freopen(path_.c_str(), "w", stderr);
    }
    std::string drain() {
        std::fflush(stderr);
        if (saved_fd_ != -1) {
            caliper_test::restore_stderr(saved_fd_);
            saved_fd_ = -1;
        }
        std::ifstream in(path_);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }
    ~StderrTap() {
        drain();
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }
private:
    std::string path_;
    int saved_fd_ = -1;
};

}  // namespace

// Defined in ../install/embed_c_check.c, which includes the embed headers as C.
extern "C" uint32_t caliper_embed_c_check_version(void);
extern "C" void caliper_embed_c_check_set_error(CaliperCore* core, const char* message);

TEST_CASE("embed/version: the library reports the version of its header; no core needed") {
    const uint32_t v = caliper_embed_api_version();
    CHECK(v == (uint32_t)CALIPER_EMBED_VERSION);
    CHECK((v >> 16) == (uint32_t)CALIPER_EMBED_API_VERSION);
    CHECK(CALIPER_EMBED_VERSION_MINOR == 2);
    CHECK(((v >> 8) & 0xffu) == (uint32_t)CALIPER_EMBED_VERSION_MINOR);
    CHECK(((v >> 8) & 0xffu) == 2u);
    CHECK((v & 0xffu) == (uint32_t)CALIPER_EMBED_VERSION_PATCH);
    CHECK(v == (uint32_t)CALIPER_EMBED_MAKE_VERSION(2, 2, 0));
    // The encoding is part of the interface: (major << 16) | (minor << 8) | patch.
    CHECK(CALIPER_EMBED_MAKE_VERSION(1, 4, 0) == 0x010400);
    CHECK(CALIPER_EMBED_MAKE_VERSION(2, 0, 3) == 0x020003);
    // The call has C linkage and is reachable from C.
    CHECK(caliper_embed_c_check_version() == v);
}

TEST_CASE("embed/gate: one core per process; create-destroy cycles twice") {
    CaliperCoreDesc d = base_desc();

    auto owner = caliper_test::create_core(d);
    CaliperCore* a = owner.get();
    REQUIRE(a != nullptr);

    // A second live core is refused with an honest NULL (not a crash).
    auto second = caliper_test::create_core(d);
    CaliperCore* b = second.get();
    CHECK(b == nullptr);

    owner.reset();

    // The lock cleared on shutdown, so a fresh create succeeds — twice in one
    // process (the ImGui context + service registry cycle cleanly).
    owner = caliper_test::create_core(d);
    CaliperCore* c = owner.get();
    REQUIRE(c != nullptr);
}

TEST_CASE("embed/gate: frame + event before a canvas refuse without crashing") {
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    // No canvas yet: frame is a no-op that records an honest error.
    caliper_core_frame(core);
    CHECK(std::string(caliper_core_last_error(core)).find("canvas") !=
          std::string::npos);

    // Event before a canvas: silently ignored, no crash.
    CaliperInputEvent ev{};
    ev.struct_size = sizeof ev;
    ev.type = CALIPER_EVENT_MOUSE_MOVE;
    ev.x = 10.0f; ev.y = 10.0f;
    caliper_core_event(core, &ev);
}

TEST_CASE("embed/offscreen: load hello_world, pump, read non-blank pixels, clean shutdown" *
          doctest::test_suite("gpu")) {
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    const int W = 256, H = 256;
    CaliperCanvasDesc c = offscreen_desc(W, H);
    if (caliper_test::force_no_gpu() ||
        !caliper_core_attach_canvas(core, nullptr, &c)) {
        CALIPER_NOTE_NO_GPU("no embeddable GPU (offscreen attach failed): "
                << std::string(caliper_core_last_error(core)));
        return;
    }

    // Double attach is refused (one canvas per core in v0).
    CHECK(caliper_core_attach_canvas(core, nullptr, &c) == 0);

    // With a canvas attached, an unknown manifest id is an honest refusal
    // (this is where the unknown-id path is genuinely reached — before a canvas
    // the W1 gate below refuses first).
    CHECK(caliper_core_load_instrument(core, "ai.caliperapp.test.does-not-exist") == 0);

    // Capture the empty clear frame before loading an instrument.
    caliper_core_frame(core);
    std::vector<uint8_t> clear_px((size_t)W * H * 4, 0);
    REQUIRE(caliper_core_read_pixels(core, clear_px.data(), W * 4) == 1);

    REQUIRE(caliper_core_load_instrument(core, "ai.caliperapp.hello-world") == 1);

    caliper_core_frame(core);   // ImGui measures a new window before its first visible draw.
    caliper_core_frame(core);

    std::vector<uint8_t> px((size_t)W * H * 4, 0);
    REQUIRE(caliper_core_read_pixels(core, px.data(), W * 4) == 1);

    // The instrument must change the empty canvas.
    CHECK(px != clear_px);

    caliper_core_unload_instrument(core);
    owner.reset();
}

TEST_CASE("embed/offscreen: each of 32 canvases in one process starts its renderer" * doctest::test_suite("gpu")) {
    CaliperCoreDesc d = base_desc();
    CaliperCanvasDesc c = offscreen_desc(16, 16);
    for (int canvas = 1; canvas <= 32; ++canvas) {
        CAPTURE(canvas);
        const std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)> core(caliper_core_create(&d),
                                                                                  caliper_core_shutdown);
        REQUIRE(core);
        const bool attached = !caliper_test::force_no_gpu() && caliper_core_attach_canvas(core.get(), nullptr, &c);
        const std::string error = caliper_core_last_error(core.get());
        if (!attached && canvas == 1) CALIPER_SKIP_NO_GPU("no embeddable GPU (offscreen attach failed): " << error);
        INFO(error);
        REQUIRE(attached);
    }
}

TEST_CASE("embed/gate: load before a canvas refuses (W1); read_pixels needs a canvas") {
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    // W1: loading an instrument before a canvas is attached is an honest refusal
    // (the instrument's launch + first frame touch the renderer's ImGui backend,
    // which canvas_init wires). No canvas here — even the fixture id refuses,
    // and the reason names the canvas so the embedder knows the fix.
    CHECK(caliper_core_load_instrument(core, "ai.caliperapp.hello-world") == 0);
    CHECK(std::string(caliper_core_last_error(core)).find("canvas") !=
          std::string::npos);

    std::vector<uint8_t> px(16, 0);
    CHECK(caliper_core_read_pixels(core, px.data(), 4) == 0);   // no canvas

    owner.reset();
}

// ---------------------------------------------------------------------------
// Reload / swap / failed-load semantics (final-review fix pass). load_instrument is
// teardown-first: any active instrument is torn down (workers joined, THEN instance)
// BEFORE the new launch. These three lock the documented consequences. All need
// a live offscreen canvas, so they self-skip headless like the pixel case.
// ---------------------------------------------------------------------------
namespace {
int         g_fault_count = 0;
std::string g_last_fault_id;
void record_fault(void*, const char* id, const char*) {
    ++g_fault_count;
    g_last_fault_id = id ? id : "";
}
}  // namespace

TEST_CASE("embed/reload: same-id load is a clean restart (on_cleanup then on_init)" * doctest::test_suite("gpu")) {
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    CaliperCanvasDesc c = offscreen_desc(128, 128);
    if (caliper_test::force_no_gpu() ||
        !caliper_core_attach_canvas(core, nullptr, &c)) {
        CALIPER_NOTE_NO_GPU("no embeddable GPU (same-id restart case): "
                << std::string(caliper_core_last_error(core)));
        return;
    }

    REQUIRE(caliper_core_load_instrument(core, "ai.caliperapp.hello-world") == 1);
    caliper_core_frame(core);

    // Reload the SAME id: the running instance is torn down (on_cleanup) and a
    // fresh one launched (on_init), in that order — a restart, not a no-op or a
    // carry-over.
    std::string log;
    {
        StderrTap tap;
        REQUIRE(caliper_core_load_instrument(core, "ai.caliperapp.hello-world") == 1);
        log = tap.drain();
    }
    auto cleanup_at = log.find("hello_world.on_cleanup");
    auto init_at    = log.find("hello_world.on_init");
    CHECK(cleanup_at != std::string::npos);
    CHECK(init_at    != std::string::npos);
    CHECK(cleanup_at < init_at);   // teardown-first: cleanup precedes reinit

    caliper_core_frame(core);      // the restarted instrument still renders
    caliper_core_unload_instrument(core);
    owner.reset();
}

#ifndef CALIPER_TESTS_NO_TORCH_INSTRUMENTS
TEST_CASE("embed/reload: load a different id after active swaps instruments" * doctest::test_suite("gpu")) {
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    CaliperCanvasDesc c = offscreen_desc(256, 256);
    if (caliper_test::force_no_gpu() ||
        !caliper_core_attach_canvas(core, nullptr, &c)) {
        CALIPER_NOTE_NO_GPU("no embeddable GPU (swap case): "
                << std::string(caliper_core_last_error(core)));
        return;
    }

    caliper_core_frame(core);
    std::vector<uint8_t> clear_px((size_t)256 * 256 * 4, 0);
    REQUIRE(caliper_core_read_pixels(core, clear_px.data(), 256 * 4) == 1);

    REQUIRE(caliper_core_load_instrument(core, "ai.caliperapp.hello-world") == 1);
    caliper_core_frame(core);

    // Swap to a DIFFERENT instrument: hello_world is torn down (on_cleanup) and
    // mnist launched. Under teardown-first, old jobs are joined before the new
    // instrument initializes.
    std::string log;
    {
        StderrTap tap;
        REQUIRE(caliper_core_load_instrument(core, "ai.caliperapp.mnist") == 1);
        log = tap.drain();
    }
    CHECK(log.find("hello_world.on_cleanup") != std::string::npos);   // old torn down

    caliper_core_frame(core);   // ImGui measures a new window before its first visible draw.
    caliper_core_frame(core);
    std::vector<uint8_t> px((size_t)256 * 256 * 4, 0);
    REQUIRE(caliper_core_read_pixels(core, px.data(), 256 * 4) == 1);
    CHECK(px != clear_px);

    caliper_core_unload_instrument(core);
    owner.reset();
}
#endif

TEST_CASE("embed/reload: a failed load after an active instrument leaves NO instrument" * doctest::test_suite("gpu")) {
    g_fault_count = 0;
    g_last_fault_id.clear();

    CaliperCoreDesc d = base_desc();
    d.crash_fn = &record_fault;
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    CaliperCanvasDesc c = offscreen_desc(128, 128);
    if (caliper_test::force_no_gpu() ||
        !caliper_core_attach_canvas(core, nullptr, &c)) {
        CALIPER_NOTE_NO_GPU("no embeddable GPU (failed-load case): "
                << std::string(caliper_core_last_error(core)));
        return;
    }

    caliper_core_frame(core);
    std::vector<uint8_t> empty((size_t)c.width * c.height * 4);
    REQUIRE(caliper_core_read_pixels(core, empty.data(), c.width * 4) == 1);

    REQUIRE(caliper_core_load_instrument(core, "ai.caliperapp.hello-world") == 1);
    caliper_core_frame(core);

    // Force the NEXT launch to fail cleanly (initialize() returns false). Per
    // teardown-first semantics the active hello_world is destroyed BEFORE that
    // launch, so the refusal leaves NO instrument — not the old one, not a phantom index.
    caliper::platform::set_environment("CALIPER_HELLO_WORLD_INIT_FAIL", "1");
    CHECK(caliper_core_load_instrument(core, "ai.caliperapp.hello-world") == 0);
    caliper::platform::set_environment("CALIPER_HELLO_WORLD_INIT_FAIL", nullptr);

    // A frame with no instrument must match the initial clear frame and
    // fires NO spurious fault callback (the previous order left a dangling
    // active index that frame() would have surfaced as a crash).
    caliper_core_frame(core);
    std::vector<uint8_t> clear_px((size_t)128 * 128 * 4, 0);
    REQUIRE(caliper_core_read_pixels(core, clear_px.data(), 128 * 4) == 1);
    CHECK(clear_px == empty);
    CHECK(g_fault_count == 0);

#ifndef CALIPER_TESTS_NO_TORCH_INSTRUMENTS
    // The core is still fully usable — a fresh load of a DIFFERENT instrument
    // succeeds and renders. (The init-failed hello_world entry is itself now marked
    // Failed by the loader and can't be relaunched — existing loader policy,
    // orthogonal to the embed teardown-order fix under test here.)
    REQUIRE(caliper_core_load_instrument(core, "ai.caliperapp.mnist") == 1);
    caliper_core_frame(core);   // ImGui measures a new window before its first visible draw.
    caliper_core_frame(core);
    std::vector<uint8_t> px((size_t)128 * 128 * 4, 0);
    REQUIRE(caliper_core_read_pixels(core, px.data(), 128 * 4) == 1);
    CHECK(px != clear_px);
#endif

    caliper_core_unload_instrument(core);
    owner.reset();
}

// ---------------------------------------------------------------------------
// §7 host-axis byte-compare. The design's ideal is "the gfx matrix produces the
// SAME bytes under `caliper` and `embed_host`". The exe's on-screen swapchain is
// not in-process readable, and the embed offscreen canvas composites ImGui draw
// data (not a raw geometry-texture readback), so a literal end-to-end compare of
// the two composites is out of this task's honest reach.
//
// What IS the rendering seam §7 protects — and what both hosts genuinely share —
// is the tensor->texture BRIDGE upload. Here we drive it through the renderer the
// EMBED CORE created and wired (services_set_renderer at attach), via the SAME
// public caliper.tensor_bridge.v1 service an instrument uses, and byte-compare the
// readback against caliper_host::expand_u8_to_rgba8 — the IDENTICAL CPU reference
// the gfx rows (mat_u8_direct) assert against with their standalone renderer. If
// both harnesses reduce to the same bytes vs the same reference, the seam is
// byte-stable across hosts. DELTA from §7's literal ideal: bridge-upload layer,
// not the final windowed composite (stated in the L2b report).
TEST_CASE("embed/§7 host-axis: bridge upload under the embed core is byte-exact "
          "vs the shared CPU reference" * doctest::test_suite("gpu")) {
    using namespace caliper_host;

    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    const int W = 4, H = 3;
    CaliperCanvasDesc c = offscreen_desc(W, H);
    if (caliper_test::force_no_gpu() ||
        !caliper_core_attach_canvas(core, nullptr, &c)) {
        CALIPER_NOTE_NO_GPU("no embeddable GPU (offscreen attach failed, §7 case): "
                << std::string(caliper_core_last_error(core)));
        return;
    }

    // The embed core's renderer is now bound to the process bridge. Reach both
    // through the same surfaces an instrument (service) / the gfx harness (renderer)
    // would use.
    auto* bridge =
        (const CaliperTensorBridgeV1*)services_get(CALIPER_TENSOR_BRIDGE_V1);
    REQUIRE(bridge != nullptr);
    HostRenderer* r = services_renderer();
    REQUIRE(r != nullptr);

    // A deterministic (H,W,4) u8 tensor — a fixed, contiguous pattern.
    std::vector<uint8_t> src((size_t)H * W * 4);
    for (size_t i = 0; i < src.size(); ++i) src[i] = (uint8_t)(i * 7 + 3);

    CaliperTensor t{};
    t.struct_size = sizeof t;
    t.data = src.data();
    t.dtype = CALIPER_DT_U8;
    t.ndim = 3;
    t.shape[0] = H; t.shape[1] = W; t.shape[2] = 4;
    t.strides[0] = W * 4; t.strides[1] = 4; t.strides[2] = 1;
    t.device = CALIPER_DEV_CPU;

    CaliperTextureId id = bridge->texture_from_tensor(&t, 0);
    REQUIRE(id != 0);

    std::vector<uint8_t> got = r->debug_readback_rgba8(id, W, H);
    std::vector<uint8_t> ref((size_t)W * H * 4);
    expand_u8_to_rgba8(src.data(), W, H, 4, ref.data());

    REQUIRE(got.size() == ref.size());
    CHECK(got == ref);   // byte-exact: the embed-core-wired seam == the CPU ref

    bridge->release_texture(id);
    owner.reset();
}

// ===========================================================================
// v1.1 — get_service for hosts (the P2/P3 "consumer" surface). These cases are
// GPU-FREE (metrics/jobs need no renderer), so they run on headless CI too.
// ===========================================================================

TEST_CASE("embed/get_service: known ids vend the process table; unknown/null refuse") {
    // NULL core -> NULL (no create needed; the contract is checkable up front).
    CHECK(caliper_core_get_service(nullptr, CALIPER_METRICS_V1) == nullptr);

    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    // No canvas attached: metrics/jobs are frame-thread-independent and vend now.
    const void* metrics = caliper_core_get_service(core, CALIPER_METRICS_V1);
    const void* jobs    = caliper_core_get_service(core, CALIPER_JOBS_V1);
    CHECK(metrics != nullptr);
    CHECK(jobs != nullptr);

    // The SAME process-static table an instrument gets via CaliperHost.get_service.
    bool same_as_instrument_table = (metrics == caliper_host::services_get(CALIPER_METRICS_V1));
    CHECK(same_as_instrument_table);

    // Unknown id and NULL id -> NULL, never UB.
    CHECK(caliper_core_get_service(core, "does.not.exist.v1") == nullptr);
    CHECK(caliper_core_get_service(core, nullptr) == nullptr);
}

// A non-frame host thread queries metrics.v1
// rows while a jobs.v1 worker streams them in — the wx
// UI reading a live run. Asserts monotonic visibility (row count never shrinks)
// and no torn reads. The writer publishes N rows, which end the read loop.
namespace {
struct ScalarStream { const CaliperMetricsV1* m; uint64_t run; int n; };
void stream_scalars(void* user, const CaliperJobControl*) {
    ScalarStream* s = (ScalarStream*)user;
    for (int i = 0; i < s->n; ++i)
        s->m->scalar(s->run, "loss", (int64_t)i, (double)i);
}
}  // namespace

TEST_CASE("embed/get_service: the Compass case — a host thread reads metrics.v1 "
          "rows while a jobs.v1 worker streams them") {
    CaliperCoreDesc d = base_desc();
    ScalarStream s{};  // Shutdown joins the worker before its input goes out of scope.
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    auto* metrics = (const CaliperMetricsV1*)caliper_core_get_service(core, CALIPER_METRICS_V1);
    auto* jobs    = (const CaliperJobsV1*)caliper_core_get_service(core, CALIPER_JOBS_V1);
    REQUIRE(metrics != nullptr);
    REQUIRE(jobs != nullptr);

    uint64_t run = metrics->begin_run("compass", "stream");
    if (run == 0) {   // metrics store failed to open on this box: no rows to read
        MESSAGE("metrics store not open — skipping the Compass streaming case");
        return;
    }

    const int N = 200;
    s = {metrics, run, N};
    uint64_t jid = jobs->submit("stream-scalars", &stream_scalars, &s);
    REQUIRE(jid != 0);

    // Reader loop on THIS (non-frame) thread, racing the worker's writes.
    caliper_host::MetricsStore& store = caliper_host::host_metrics_store();
    size_t prev = 0;
    bool shrank = false;
    bool torn = false;
    std::vector<std::pair<int64_t, double>> rows;
    do {
        rows = store.scalars(run, "loss");
        if (rows.size() < prev) shrank = true;
        prev = rows.size();
        for (size_t i = 0; i < rows.size(); ++i) {
            bool step_ok  = (rows[i].first  == (int64_t)i);
            bool value_ok = (rows[i].second == (double)i);
            if (!step_ok || !value_ok) torn = true;
        }
    } while (rows.size() < (size_t)N);

    metrics->end_run(run);

    CHECK(shrank == false);                 // monotonic visibility under the race
    CHECK(torn == false);                   // no torn / partial rows
    CHECK(rows.size() == (size_t)N);        // all streamed rows became visible

    owner.reset();            // joins the worker (cancel_all_and_join)
}

// ===========================================================================
// C0b — the metrics READ surface across the ABI (caliper.metrics.v1_1). The
// PURE-ABI Compass path: a host reads runs/scalars through get_service +
// metrics.v1_1.query (Arrow C stream), NOT the host-private MetricsStore. This
// is what an out-of-tree consumer (Compass) can actually reach. GPU-free.
// ===========================================================================
namespace {
// Drain a metrics.v1_1 (step BIGINT, value DOUBLE) Arrow stream into a vector.
// Returns false if the stream schema/rows can't be read (never throws here).
bool drain_step_value(ArrowArrayStream* st,
                      std::vector<std::pair<int64_t, double>>& out) {
    ArrowSchema schema = {};
    if (st->get_schema(st, &schema) != 0) { st->release(st); return false; }
    if (schema.release) schema.release(&schema);
    for (;;) {
        ArrowArray array = {};
        if (st->get_next(st, &array) != 0) { st->release(st); return false; }
        if (!array.release) break;                      // end of stream (spec)
        const ArrowArray* cs = array.children[0];
        const ArrowArray* cv = array.children[1];
        const int64_t* sp = (const int64_t*)cs->buffers[1];
        const double*  vp = (const double*)cv->buffers[1];
        for (int64_t i = 0; i < array.length; i++)
            out.emplace_back(sp[cs->offset + i], vp[cv->offset + i]);
        array.release(&array);
    }
    st->release(st);
    return true;
}
}  // namespace

TEST_CASE("embed/metrics.v1_1: a host reads runs+scalars via the ABI (Arrow) "
          "while a jobs.v1 worker streams them; non-SELECT refused") {
    CaliperCoreDesc d = base_desc();
    ScalarStream s{};  // Shutdown joins the worker before its input goes out of scope.
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    auto* metrics = (const CaliperMetricsV1*)caliper_core_get_service(core, CALIPER_METRICS_V1);
    auto* reader  = (const CaliperMetricsV1_1*)caliper_core_get_service(core, CALIPER_METRICS_V1_1);
    auto* jobs    = (const CaliperJobsV1*)caliper_core_get_service(core, CALIPER_JOBS_V1);
    REQUIRE(metrics != nullptr);
    REQUIRE(reader != nullptr);
    REQUIRE(jobs != nullptr);

    // v1_1 vends the SAME process-static table an instrument would get.
    bool same_as_instrument_table =
        ((const void*)reader == caliper_host::services_get(CALIPER_METRICS_V1_1));
    CHECK(same_as_instrument_table);

    uint64_t run = metrics->begin_run("compass", "arrow-stream");
    if (run == 0) {   // metrics store failed to open on this box: nothing to read
        MESSAGE("metrics store not open — skipping the metrics.v1_1 Arrow case");
        return;
    }

    const int N = 200;
    s = {metrics, run, N};
    uint64_t jid = jobs->submit("stream-scalars", &stream_scalars, &s);
    REQUIRE(jid != 0);

    // Host-thread reader loop, purely through the ABI: query() a fresh Arrow
    // stream each pass until the worker publishes its last row.
    const std::string sql =
        "SELECT step, value FROM scalars WHERE run = " + std::to_string(run) +
        " AND tag = 'loss' ORDER BY step";
    size_t prev = 0; bool shrank = false, torn = false;
    std::vector<std::pair<int64_t, double>> rows;
    do {
        rows.clear();
        ArrowArrayStream st = {};
        REQUIRE(reader->query(sql.c_str(), &st) == true);
        REQUIRE(drain_step_value(&st, rows) == true);
        if (rows.size() < prev) shrank = true;
        prev = rows.size();
        for (size_t i = 0; i < rows.size(); ++i)
            if (rows[i].first != (int64_t)i || rows[i].second != (double)i) torn = true;
    } while (rows.size() < (size_t)N);

    metrics->end_run(run);

    CHECK(shrank == false);              // monotonic visibility under the race
    CHECK(torn == false);                // no torn / partial rows
    CHECK(rows.size() == (size_t)N);     // all streamed rows became visible

    // List runs through the ABI too (the runs-browser query).
    {
        ArrowArrayStream st = {};
        REQUIRE(reader->query("SELECT COUNT(*) FROM runs", &st) == true);
        ArrowSchema sc = {}; REQUIRE(st.get_schema(&st, &sc) == 0);
        if (sc.release) sc.release(&sc);
        ArrowArray a = {}; REQUIRE(st.get_next(&st, &a) == 0);
        REQUIRE(a.release != nullptr);
        int64_t n_runs = ((const int64_t*)a.children[0]->buffers[1])[a.children[0]->offset];
        CHECK(n_runs >= 1);
        a.release(&a);
        ArrowArray end = {}; st.get_next(&st, &end);   // drain to end
        st.release(&st);
    }

    // Read-only ENFORCED across the ABI: a write is refused, the stream is never
    // filled, last_error explains, and the store is untouched (run still there).
    {
        ArrowArrayStream st = {};
        CHECK(reader->query("DROP TABLE runs", &st) == false);
        CHECK(st.release == nullptr);
        CHECK(std::string(reader->last_error()).empty() == false);

        ArrowArrayStream st2 = {};
        REQUIRE(reader->query("SELECT COUNT(*) FROM runs", &st2) == true);
        st2.release(&st2);   // the runs table survived the refused DROP
    }

    owner.reset();         // joins the worker (cancel_all_and_join)
}

// ===========================================================================
// v1.1 — data_dir routing (§3.3). A non-NULL data_dir roots the stores under
// the embedder's directory; NULL keeps the OS default byte-for-byte.
// ===========================================================================
TEST_CASE("embed/data_dir: a per-core data_dir roots the stores under it; "
          "NULL keeps the default") {
    namespace fs = std::filesystem;
    // A temp root distinct from the default app-data, of this run's own
    // (../support/test_temp.h, portable). Cleaned up front as well, so nothing stale can
    // mask the "landed under root" assertion.
    fs::path root = caliper_test::unique_temp_path("caliper_embed_datadir_test");
    std::error_code ec;
    fs::remove_all(root, ec);

    // --- data_dir set: the metrics store must land UNDER root ---
    CaliperCoreDesc d = base_desc();
    std::string root_str = root.string();
    d.data_dir = root_str.c_str();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    // Drive a metrics write so the store is exercised (opened at create).
    auto* metrics = (const CaliperMetricsV1*)caliper_core_get_service(core, CALIPER_METRICS_V1);
    REQUIRE(metrics != nullptr);
    uint64_t run = metrics->begin_run("proj", "r0");
    metrics->scalar(run, "loss", 0, 1.0);
    metrics->end_run(run);

    bool db_under_root = fs::exists(root / "metrics.duckdb");
    owner.reset();
    CHECK(db_under_root);   // routed under the embedder's directory, not default

    // --- data_dir NULL: the default root is used, and the override did NOT leak ---
    CaliperCoreDesc d2 = base_desc();
    d2.data_dir = nullptr;
    owner = caliper_test::create_core(d2);
    CaliperCore* core2 = owner.get();
    REQUIRE(core2 != nullptr);

    // After a shut-down override, path resolution is back to the OS default:
    // the resolved metrics path must NOT sit under the temp root.
    std::string def_path = caliper::app_data_path("metrics.duckdb");
    bool default_restored = (def_path.find(root_str) == std::string::npos);
    CHECK(default_restored);

    owner.reset();
    fs::remove_all(root, ec);
}

// ===========================================================================
// v1.1 — log.v1 routing (§3.3). An installed log_fn captures instrument log lines
// (tagged "[instrument] ") that were stderr-only in v0; with NO log_fn the caliper
// exe path stays stderr, unchanged.
// ===========================================================================
namespace {
std::mutex  g_log_mu;
std::string g_log_capture;
int         g_instrument_log_level = -1;   // the level of the last "[instrument] " line
void capture_log_fn(void*, int level, const char* msg) {
    std::lock_guard<std::mutex> lk(g_log_mu);
    const std::string line = msg ? msg : "";
    if (line.rfind("[instrument] ", 0) == 0) g_instrument_log_level = level;
    g_log_capture += line;
    g_log_capture += "\n";
}
int instrument_log_level() {
    std::lock_guard<std::mutex> lk(g_log_mu);
    return g_instrument_log_level;
}
std::string drain_log_capture() {
    std::lock_guard<std::mutex> lk(g_log_mu);
    return g_log_capture;
}
void reset_log_capture() {
    std::lock_guard<std::mutex> lk(g_log_mu);
    g_log_capture.clear();
}
}  // namespace

TEST_CASE("embed/log: with log_fn installed, a log.v1 line reaches the sink "
          "tagged, NOT raw stderr") {
    reset_log_capture();
    CaliperCoreDesc d = base_desc();
    d.log_fn = &capture_log_fn;
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    auto* log = (const CaliperLogV1*)caliper_core_get_service(core, CALIPER_LOG_V1);
    REQUIRE(log != nullptr);

    // Drive log.v1 directly (GPU-free): the instrument-facing service an instrument uses.
    std::string err;
    {
        StderrTap tap;
        log->log(CALIPER_LOG_INFO, "compass-log-probe");
        err = tap.drain();
    }
    std::string cap = drain_log_capture();
    bool reached_sink       = cap.find("compass-log-probe") != std::string::npos;
    bool tagged_instrument  = cap.find("[instrument] compass-log-probe") != std::string::npos;
    bool absent_from_stderr = err.find("compass-log-probe") == std::string::npos;
    CHECK(reached_sink);
    CHECK(tagged_instrument);
    CHECK(absent_from_stderr);

    owner.reset();
}

// The host treats a level outside 0 to 3 as CALIPER_LOG_INFO (caliper/services/log_v1.h), also for the log_fn.
TEST_CASE("embed/log: log_fn receives each declared level, and INFO for a level outside the range") {
    CaliperCoreDesc d = base_desc();
    d.log_fn = &capture_log_fn;
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    auto* log = (const CaliperLogV1*)caliper_core_get_service(core, CALIPER_LOG_V1);
    REQUIRE(log != nullptr);

    const std::pair<int, int> levels[] = {{-1, CALIPER_LOG_INFO},  {CALIPER_LOG_DEBUG, CALIPER_LOG_DEBUG},
                                          {4, CALIPER_LOG_INFO},   {CALIPER_LOG_INFO, CALIPER_LOG_INFO},
                                          {99, CALIPER_LOG_INFO},  {CALIPER_LOG_WARN, CALIPER_LOG_WARN},
                                          {-99, CALIPER_LOG_INFO}, {CALIPER_LOG_ERROR, CALIPER_LOG_ERROR}};
    for (const auto& [given, expected] : levels) {
        CAPTURE(given);
        log->log(static_cast<CaliperLogLevel>(given), "level probe");
        CHECK(instrument_log_level() == expected);
    }
}

TEST_CASE("embed/log: without log_fn, log.v1 still writes stderr (exe path unchanged)") {
    CaliperCoreDesc d = base_desc();   // no log_fn: the caliper exe configuration
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    auto* log = (const CaliperLogV1*)caliper_core_get_service(core, CALIPER_LOG_V1);
    REQUIRE(log != nullptr);

    std::string err;
    {
        StderrTap tap;
        log->log(CALIPER_LOG_WARN, "compass-stderr-probe");
        err = tap.drain();
    }
    bool on_stderr = err.find("compass-stderr-probe") != std::string::npos;
    CHECK(on_stderr);   // the built-in stderr writer, exactly as v0 / the exe

    owner.reset();
}

TEST_CASE("embed/log: a live instrument's log.v1 line routes to the embedder sink, "
          "not stderr" * doctest::test_suite("gpu")) {
    reset_log_capture();
    CaliperCoreDesc d = base_desc();
    d.log_fn = &capture_log_fn;
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    CaliperCanvasDesc c = offscreen_desc(128, 128);
    if (caliper_test::force_no_gpu() ||
        !caliper_core_attach_canvas(core, nullptr, &c)) {
        CALIPER_NOTE_NO_GPU("no embeddable GPU (instrument-log routing case): "
                << std::string(caliper_core_last_error(core)));
        return;
    }

    // hello_world.on_init logs "hello_world.on_init" through caliper.log.v1 (host.log_info).
    std::string err;
    {
        StderrTap tap;
        int loaded = caliper_core_load_instrument(core, "ai.caliperapp.hello-world");
        REQUIRE(loaded == 1);
        caliper_core_frame(core);
        err = tap.drain();
    }
    std::string cap = drain_log_capture();
    bool instrument_line_at_sink = cap.find("hello_world.on_init") != std::string::npos;
    bool instrument_line_off_stderr = err.find("hello_world.on_init") == std::string::npos;
    CHECK(instrument_line_at_sink);       // reached the embedder's log pane
    CHECK(instrument_line_off_stderr);    // no longer leaks to raw stderr

    caliper_core_unload_instrument(core);
    owner.reset();
}

// ===========================================================================
// No fallback renderer (renderer core, step 5). Where the platform's renderer
// cannot start, attach_canvas refuses with one message that names it and why;
// CALIPER_RENDERER=gl, which asks for the removed OpenGL renderer, is refused
// at create. CALIPER_TEST_RENDERER_FAIL=1 makes the renderer's start fail, so
// both run headless on any machine, with or without a GPU.
// ===========================================================================
namespace {
using caliper_test::kPlatformRenderer;
using caliper_test::kNoFallbackNotice;
using caliper_test::kGlAdvice;
using caliper_test::ScopedEnv;
}  // namespace

TEST_CASE("embed/refusal: a renderer that cannot start refuses attach_canvas with its reason") {
    ScopedEnv fail("CALIPER_TEST_RENDERER_FAIL", "1");
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    CaliperCanvasDesc c = offscreen_desc(64, 64);
    CHECK(caliper_core_attach_canvas(core, nullptr, &c) == 0);
    CHECK(std::string(caliper_core_last_error(core)) ==
          std::string("attach_canvas: the ") + kPlatformRenderer +
              " renderer could not start (CALIPER_TEST_RENDERER_FAIL=1 made its start fail)" +
              kNoFallbackNotice);

    // The core stays usable after the refusal: a frame refuses for want of a canvas.
    caliper_core_frame(core);
    CHECK(std::string(caliper_core_last_error(core)).find("no canvas attached") !=
          std::string::npos);
}

TEST_CASE("embed/refusal: CALIPER_RENDERER=gl is refused at create, and the log says OpenGL was removed") {
    reset_log_capture();
    {
        ScopedEnv gl("CALIPER_RENDERER", "gl");
        CaliperCoreDesc d = base_desc();
        d.log_fn = &capture_log_fn;
        CHECK(caliper_test::create_core(d) == nullptr);
    }
    const std::string expected =
        std::string("caliper_core_create: CALIPER_RENDERER=gl asks for the OpenGL renderer, "
                    "which was removed; ") + kGlAdvice;
    CHECK(drain_log_capture().find(expected) != std::string::npos);

    // The refusal released the one-core slot: the next create succeeds.
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);
}

// ===========================================================================
// v1.2 — built-in tensor views (caliper_core_view_*). The Python entry point's
// caliper.show: the core draws a host tensor itself. Byte-exact against the
// SAME CPU reference the bridge/gfx rows use (map_f32_to_rgba8 + colormap_lut),
// at two levels — the view's texture (view_readback) and the composited canvas
// and the composited canvas. The Metal cases also test buffer imports at nonzero offsets.

TEST_CASE("embed/views: colormap_lut ABI == the bridge's internal LUTs") {
    for (int32_t cm = 0; cm < 16; ++cm) {
        uint32_t lut[256] = {};
        REQUIRE(caliper_core_colormap_lut(cm, lut) == 1);
        CHECK(std::memcmp(lut, caliper_host::colormap_lut(cm), sizeof lut) == 0);
        CHECK((lut[0] >> 24) == 0xffu);   // opaque
    }
    uint32_t lut[256];
    CHECK(caliper_core_colormap_lut(16, lut) == 0);
    CHECK(caliper_core_colormap_lut(-1, lut) == 0);
}

TEST_CASE("embed/views: RAW f32 ramp (CPU) — texture and canvas byte-exact vs the "
          "CPU colormap reference" * doctest::test_suite("gpu")) {
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);
    const int W = 64, H = 48;
    CaliperCanvasDesc c = offscreen_desc(W, H);
    if (caliper_test::force_no_gpu() ||
        !caliper_core_attach_canvas(core, nullptr, &c)) {
        CALIPER_NOTE_NO_GPU("no embeddable GPU (RAW ramp case): "
                << std::string(caliper_core_last_error(core)));
        return;
    }

    std::vector<float> ramp = ramp_f32(W, H);
    CaliperTensor t = make_tensor(ramp.data(), CALIPER_DT_F32, {H, W}, CALIPER_DEV_CPU);
    PanelDesc vd = make_view("ramp", &t, CALIPER_VIEW_FLAG_RAW, 0, 0.0f, 1.0f);
    REQUIRE_MESSAGE(caliper_core_view_tensor(core, &vd) == 1,
                    std::string(caliper_core_last_error(core)));
    CHECK(caliper_core_view_count(core) == 1);

    int ok = 0;
    CaliperViewInfo vi = view_info(core, "ramp", &ok);
    REQUIRE(ok == 1);
    CHECK(std::string(vi.path) == "cpu-staged");
    CHECK(vi.imported == 0);
    CHECK(vi.width == W);
    CHECK(vi.height == H);
    CHECK(vi.device == CALIPER_DEV_CPU);
    CHECK(vi.updates == 1);
    CHECK(vi.creates == 1);

    const std::vector<uint8_t> ref = map_ref(ramp, W, H, 0, 0.0f, 1.0f);

    // Texture level: byte-exact.
    CHECK(view_readback(core, "ramp", W, H) == ref);

    // Canvas level: the RAW view composites 1:1 at (0,0), nearest-sampled.
    caliper_core_frame(core);
    caliper_core_frame(core);
    std::vector<uint8_t> px((size_t)W * H * 4, 0);
    REQUIRE(caliper_core_read_pixels(core, px.data(), W * 4) == 1);
    const int diff = max_abs_diff(px, ref);
    MESSAGE("RAW ramp canvas vs reference: max abs diff = " << diff);
    CHECK(diff == 0);

    owner.reset();
}


TEST_CASE("embed/views: windowed view draws (chrome + image) next to nothing else" * doctest::test_suite("gpu")) {
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);
    CaliperCanvasDesc c = offscreen_desc(256, 256);
    if (caliper_test::force_no_gpu() ||
        !caliper_core_attach_canvas(core, nullptr, &c)) {
        CALIPER_NOTE_NO_GPU("no embeddable GPU (windowed view case): "
                << std::string(caliper_core_last_error(core)));
        return;
    }
    // Save the exact clear frame for comparison after removal.
    caliper_core_frame(core);
    std::vector<uint8_t> clear_px((size_t)256 * 256 * 4, 0);
    REQUIRE(caliper_core_read_pixels(core, clear_px.data(), 256 * 4) == 1);

    // A 16x16 ramp in a normal window (magnified, nearest): bright yellow end.
    std::vector<float> ramp = ramp_f32(16, 16);
    CaliperTensor t = make_tensor(ramp.data(), CALIPER_DT_F32, {16, 16}, CALIPER_DEV_CPU);
    PanelDesc vd = make_view("weights", &t, 0);
    REQUIRE(caliper_core_view_tensor(core, &vd) == 1);
    caliper_core_frame(core);   // ImGui measures a new window before its first visible draw.
    caliper_core_frame(core);
    std::vector<uint8_t> px((size_t)256 * 256 * 4, 0);
    REQUIRE(caliper_core_read_pixels(core, px.data(), 256 * 4) == 1);
    CHECK(px != clear_px);

    // Removing it returns the canvas byte-for-byte to the clear.
    CHECK(caliper_core_view_remove(core, "weights") == 1);
    CHECK(caliper_core_view_count(core) == 0);
    caliper_core_frame(core);
    REQUIRE(caliper_core_read_pixels(core, px.data(), 256 * 4) == 1);
    CHECK(px == clear_px);

    owner.reset();
}

TEST_CASE("embed/views: gates refuse honestly; shutdown with live views is clean" * doctest::test_suite("gpu")) {
    CaliperCoreDesc d = base_desc();
    auto owner = caliper_test::create_core(d);
    CaliperCore* core = owner.get();
    REQUIRE(core != nullptr);

    std::vector<float> f(8 * 8, 0.5f);
    CaliperTensor tf = make_tensor(f.data(), CALIPER_DT_F32, {8, 8}, CALIPER_DEV_CPU);
    PanelDesc vd = make_view("v", &tf, 0);

    // Before a canvas: refused, reason names the canvas.
    CHECK(caliper_core_view_tensor(core, &vd) == 0);
    CHECK(std::string(caliper_core_last_error(core)).find("canvas") != std::string::npos);
    CHECK(caliper_core_view_count(core) == 0);

    // Unknown names.
    CaliperViewInfo vi{};
    vi.struct_size = sizeof vi;
    CHECK(caliper_core_view_info(core, "nope", &vi) == 0);
    CHECK(caliper_core_view_remove(core, "nope") == 0);
    uint8_t one[4];
    CHECK(caliper_core_view_readback(core, "nope", one, sizeof one) == 0);
    // Null core is safe everywhere.
    CHECK(caliper_core_view_tensor(nullptr, &vd) == 0);
    CHECK(caliper_core_view_count(nullptr) == 0);

    CaliperCanvasDesc c = offscreen_desc(64, 64);
    if (caliper_test::force_no_gpu() ||
        !caliper_core_attach_canvas(core, nullptr, &c)) {
        CALIPER_NOTE_NO_GPU("no embeddable GPU (the gates case's canvas half): "
                << std::string(caliper_core_last_error(core)));
        owner.reset();
        return;
    }

    // Short struct_size.
    PanelDesc shortd = vd;
    shortd.struct_size = sizeof(PanelDesc) - 4;
    CHECK(caliper_core_view_tensor(core, &shortd) == 0);
    // Empty name.
    PanelDesc noname = vd;
    noname.name = "";
    CHECK(caliper_core_view_tensor(core, &noname) == 0);
    // Wrong rank/dtype.
    std::vector<uint8_t> u(8 * 8 * 4, 0);
    CaliperTensor t2u8 = make_tensor(u.data(), CALIPER_DT_U8, {8, 32}, CALIPER_DEV_CPU);
    vd.tensor = &t2u8;
    CHECK(caliper_core_view_tensor(core, &vd) == 0);
    CHECK(std::string(caliper_core_last_error(core)).find("want a 2-D f32") != std::string::npos);
    // Non-contiguous.
    CaliperTensor tnc = tf;
    tnc.strides[0] = 16;
    vd.tensor = &tnc;
    CHECK(caliper_core_view_tensor(core, &vd) == 0);
    CHECK(std::string(caliper_core_last_error(core)).find("contiguous") != std::string::npos);
    // Bad colormap.
    vd.tensor = &tf;
    vd.colormap = 16;
    CHECK(caliper_core_view_tensor(core, &vd) == 0);
    CHECK(std::string(caliper_core_last_error(core)).find("colormap") != std::string::npos);
    vd.colormap = 0;
    CHECK(caliper_core_view_count(core) == 0);   // no failed call left a view

    check_device_shutdown(core, vd, tf);
    if (core) {
        vd.name = "live";
        vd.tensor = &tf;
        CHECK(caliper_core_view_tensor(core, &vd) == 1);
        caliper_core_frame(core);
        owner.reset();   // live view: released before the renderer
    } else {
        // The platform helper already shut down the core before it freed the device buffer.
        owner.release();
    }

    // A fresh core after a shutdown-with-views works and starts empty.
    owner = caliper_test::create_core(d);
    CaliperCore* again = owner.get();
    REQUIRE(again != nullptr);
    CHECK(caliper_core_view_count(again) == 0);
    CaliperCanvasDesc c2 = offscreen_desc(32, 32);
    if (caliper_core_attach_canvas(again, nullptr, &c2)) {
        vd.name = "after";
        vd.tensor = &tf;
        vd.flags = CALIPER_VIEW_FLAG_RAW;
        CHECK(caliper_core_view_tensor(again, &vd) == 1);
        caliper_core_frame(again);
    }
    owner.reset();
}

TEST_CASE("embed/error: last_error persists across succeeding calls and updates on set_error and raw refusals") {
    namespace fs = std::filesystem;
    const fs::path root = caliper_test::unique_temp_path("caliper_embed_c_err_test");
    std::error_code ec;
    fs::remove_all(root, ec);

    // Null core calls are safe and report an empty error string.
    CHECK(std::string(caliper_core_last_error(nullptr)).empty());
    caliper_core_set_error(nullptr, "ignored");
    caliper_embed_c_check_set_error(nullptr, "ignored");

    const std::string root_str = root.string();
    CaliperCoreDesc d = base_desc();
    d.data_dir = root_str.c_str();
    CaliperCore* core = caliper_core_create(&d);
    REQUIRE(core != nullptr);
    CHECK(std::string(caliper_core_last_error(core)).empty());

    // 1. Set a refusal through C linkage and verify caliper_core_last_error returns it.
    caliper_embed_c_check_set_error(core, "wrapper refusal");
    CHECK(std::string(caliper_core_last_error(core)) == "wrapper refusal");

    // 2. GPU-free succeeding and no-op C calls leave the recorded refusal unchanged.
    CaliperInputEvent ev{};
    ev.struct_size = sizeof(ev);
    ev.type = CALIPER_EVENT_MOUSE_MOVE;
    ev.x = 5.0f;
    ev.y = 7.0f;
    caliper_core_event(core, &ev);
    CHECK(std::string(caliper_core_last_error(core)) == "wrapper refusal");

    CHECK(caliper_core_get_service(core, CALIPER_METRICS_V1) != nullptr);
    CHECK(caliper_core_get_service(core, "does.not.exist.v1") == nullptr);
    CHECK(std::string(caliper_core_last_error(core)) == "wrapper refusal");

    caliper_core_unload_instrument(core);
    CHECK(std::string(caliper_core_last_error(core)) == "wrapper refusal");

    caliper_core_live_set_paused(core, 1);
    CHECK(caliper_core_live_paused(core) == 1);
    CHECK(std::string(caliper_core_last_error(core)) == "wrapper refusal");
    caliper_core_live_set_paused(core, 0);
    CHECK(caliper_core_live_paused(core) == 0);
    CHECK(std::string(caliper_core_last_error(core)) == "wrapper refusal");

    caliper_core_live_detach(core);
    (void)caliper_core_live_poll(core);
    CaliperLiveStatus st{};
    st.struct_size = sizeof(st);
    (void)caliper_core_live_status(core, &st, 0);
    uint32_t lut[256]{};
    CHECK(caliper_core_colormap_lut(0, lut) == 1);
    CHECK(std::string(caliper_core_last_error(core)) == "wrapper refusal");

    // 3. Raw core refusals replace the recorded text in caliper_core_last_error.
    caliper_core_frame(core);
    const std::string frame_err = caliper_core_last_error(core);
    CHECK(frame_err.find("canvas") != std::string::npos);
    CHECK(frame_err != "wrapper refusal");

    CHECK(caliper_core_load_instrument(core, "ai.caliperapp.test.missing") == 0);
    const std::string load_err = caliper_core_last_error(core);
    CHECK(load_err.find("load_instrument:") != std::string::npos);
    CHECK(load_err != frame_err);

    CHECK(caliper_core_live_attach_url(core, "ws://127.0.0.1:1/v3/stream?token=invalid") == 0);
    const std::string attach_err = caliper_core_last_error(core);
    CHECK_FALSE(attach_err.empty());
    CHECK(attach_err != load_err);

    uint8_t px[16]{};
    CHECK(caliper_core_read_pixels(core, px, 16) == 0);
    const std::string read_err = caliper_core_last_error(core);
    CHECK(read_err.find("read_pixels:") != std::string::npos);
    CHECK(read_err != attach_err);

    // Succeeding and no-op calls also preserve a core refusal.
    caliper_core_unload_instrument(core);
    caliper_core_event(core, &ev);
    CHECK(std::string(caliper_core_last_error(core)) == read_err);

    // 4. Direct caliper_core_set_error replaces a core refusal and clears on null or empty text.
    caliper_core_set_error(core, "second wrapper refusal");
    CHECK(std::string(caliper_core_last_error(core)) == "second wrapper refusal");
    caliper_core_event(core, &ev);
    CHECK(std::string(caliper_core_last_error(core)) == "second wrapper refusal");

    caliper_core_set_error(core, "");
    CHECK(std::string(caliper_core_last_error(core)).empty());

    caliper_core_set_error(core, "third wrapper refusal");
    CHECK(std::string(caliper_core_last_error(core)) == "third wrapper refusal");
    caliper_core_set_error(core, nullptr);
    CHECK(std::string(caliper_core_last_error(core)).empty());

    caliper_core_shutdown(core);
    fs::remove_all(root, ec);
}

CALIPER_GPU_TEST_MAIN()
