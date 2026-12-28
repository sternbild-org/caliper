// A scene view of the network stream: its messages in order, its errors, its queue and its values.
#include "../support/gpu_skip.h"
#include "../support/live_net_core.h"
#include "../support/live_net_producer.h"

#include "protocol/net/wire.h"
#include "runtime/draw/draw_runtime_impl.h"
#include "runtime/embed/render_stats.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/live/scene_queue.h"

#include <caliper/embed.h>
#include <caliper/live.h>
#include <caliper/live_views.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace live_net_test;
namespace wire = caliper_net::wire;
using caliper_net::Json;

// A scene and a points view draw with the library pieces, which only a build with the builder part has.
#if defined(CALIPER_HAVE_DRAW)
TEST_CASE("live/net: a scene view (protocol 3.2 draft) takes the scene's messages in order through the app's "
          "source, applies every part, transforms and class tables, refuses an encoded image, and draws") {
    std::string no_gpu;
    CaliperCore* core = net_core(320, 240, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.add_scene();
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.count("world"); }) == 1; }));
    const std::vector<std::string> caps = p.call([](FakeProducer& f) { return f.hello_caps; });
    CHECK(std::find(caps.begin(), caps.end(), CALIPER_NET_CAP_SCENES) != caps.end());

    // The state of a subscription, then two updates of one part (the newer wins wherever they
    // are taken), arrows, an entity transform, a class table, and an encoded image, the one form
    // this viewer does not draw yet.
    const std::vector<float> frame = {-1, -1, -1, 1, 1, 1}, a = {0, 0, 0, 1, 0, 0}, b = {0, 0, 0, 0, 1, 0, 0, 0, 1};
    static const uint8_t jpeg[4] = {0xff, 0xd8, 0xff, 0xd9};
    p.call([&](FakeProducer& f) {
        wire::SceneClear reset;
        reset.sub = f.sub_of.at("world");
        reset.view = "world";
        reset.seq = ++f.seq;
        reset.path = "";
        reset.reset = true;
        reset.state = true;
        f.send(reset);
        wire::SceneUpdate fr = f.scene_update("", CALIPER_NET_PART_LINES, frame, true);
        fr.state = true;
        f.send(fr);
        f.send(f.scene_update("cloud", CALIPER_NET_PART_POINTS, a, false));
        f.send(f.scene_update("cloud", CALIPER_NET_PART_POINTS, b, false));
        wire::SceneUpdate arrows = f.scene_update("arrows", CALIPER_NET_PART_POINTS, a, false);
        arrows.part = CALIPER_NET_PART_ARROWS;
        arrows.arrays.at(0).name = "origins";
        wire::Section vec = arrows.arrays.at(0);
        vec.name = "vectors";
        arrows.arrays.push_back(vec);
        f.send(arrows);
        static const float shift[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 0, 0, 1};
        wire::SceneTransforms tr;
        tr.sub = f.sub_of.at("world");
        tr.view = "world";
        tr.seq = ++f.seq;
        tr.paths = {"cloud"};
        tr.matrices = wire::Section::make("matrices", CALIPER_NET_DTYPE_F32, {1, 16}, shift, sizeof shift);
        f.send(tr);
        // A points update in two pieces of a split update, which the source puts together.
        static const float four[12] = {0, 0, 0, 1, 1, 1, 2, 0, 0, 0, 2, 0};
        wire::SceneUpdate p0 = f.scene_update("split", CALIPER_NET_PART_POINTS, {}, false);
        wire::SceneUpdate p1 = p0;
        Json first0 = Json::object(), first1 = Json::object(), rows = Json::object();
        first0.set("positions", (uint64_t)0);
        first1.set("positions", (uint64_t)2);
        rows.set("positions", (uint64_t)4);
        Json sp0 = Json::object(), sp1 = Json::object();
        sp0.set("update", (uint64_t)1);
        sp0.set("piece", (uint64_t)0);
        sp0.set("pieces", (uint64_t)2);
        sp0.set("first", first0);
        sp0.set("rows", rows);
        sp1.set("update", (uint64_t)1);
        sp1.set("piece", (uint64_t)1);
        sp1.set("pieces", (uint64_t)2);
        sp1.set("first", first1);
        p0.split = sp0;
        p1.split = sp1;
        p0.arrays = {wire::Section::make("positions", CALIPER_NET_DTYPE_F32, {2, 3}, four, 24)};
        p1.arrays = {wire::Section::make("positions", CALIPER_NET_DTYPE_F32, {2, 3}, four + 6, 24)};
        f.send(p0);
        f.send(p1);
        wire::SceneClasses cl;
        cl.sub = f.sub_of.at("world");
        cl.view = "world";
        cl.seq = ++f.seq;
        Json entry = Json::object();
        entry.set("id", Json(3));
        entry.set("label", Json("rock"));
        Json col = Json::array();
        for (int c : {10, 20, 30, 255}) col.push(Json(c));
        entry.set("color", col);
        cl.classes.push(entry);
        f.send(cl);
        wire::SceneUpdate enc = f.scene_update("photo", CALIPER_NET_PART_POINTS, a, false);
        enc.part = CALIPER_NET_PART_IMAGE;
        enc.params = Json::object();
        enc.params.set("form", Json(CALIPER_NET_FORM_ENCODED));
        enc.params.set("format", Json(CALIPER_NET_FORMAT_JPEG));
        enc.arrays = {wire::Section::make("pixels", CALIPER_NET_DTYPE_U8, {4}, jpeg, sizeof jpeg)};
        f.send(enc);
        return 0;
    });
    caliper_live_views::SceneView* sv = nullptr;
    REQUIRE(poll_until(core, [&] {
        sv = caliper_live_views::scene_view(core, "world");
        return sv && sv->counts().batches == 4 && !sv->tree().classes().empty() && !sv->notes().empty() &&
               sv->has_target();
    }));
    CHECK(sv->tree().up() == caliper_scene::Axis::PosZ);
    const caliper_scene::EntityId cl = sv->tree().find("cloud");
    const caliper_scene::Batch* cloud = sv->tree().batch(cl, caliper_scene::Primitive::Points);
    REQUIRE(cloud != nullptr);
    CHECK(cloud->count() == 3);   // the newer update
    CHECK(sv->tree().batch_static(sv->tree().root(), caliper_scene::Primitive::Lines));
    REQUIRE(sv->tree().batch(sv->tree().find("arrows"), caliper_scene::Primitive::Arrows));
    REQUIRE(sv->tree().transform(cl));
    CHECK(sv->tree().transform(cl)->at(0, 3) == 2.0);
    CHECK(sv->tree().class_label(3) == "rock");
    const caliper_scene::EntityId photo = sv->tree().find("photo");
    CHECK((!photo || sv->tree().batch(photo, caliper_scene::Primitive::Image) == nullptr));
    const auto noted = [&](const char* what) {
        for (const std::string& n : sv->notes())
            if (n.find(what) != std::string::npos) return true;
        return false;
    };
    CHECK_MESSAGE(noted("encoded images (JPEG or PNG) are not drawn yet"), sv->notes().front());
    REQUIRE(poll_until(core, [&] {
        const caliper_scene::EntityId e = sv->tree().find("split");
        const caliper_scene::Batch* b = e ? sv->tree().batch(e, caliper_scene::Primitive::Points) : nullptr;
        return b && b->count() == 4;
    }));
    REQUIRE(poll_until(core, [&] {
        const auto errs = p.call([](FakeProducer& f) { return f.errors; });
        return std::find(errs.begin(), errs.end(), CALIPER_NET_ERR_UNSUPPORTED) != errs.end();
    }));
    // The view in the registry: kind 6, its items (three points, one segment, two arrows and the
    // split update's four points), its target and a readback of it.
    CaliperLiveViewInfo vi = view_info(core, "world");
    CHECK(vi.kind == CALIPER_NET_KIND_SCENE);
    CHECK(vi.count == 3 + 1 + 2 + 4);
    CHECK(std::string(vi.path) == "copied-from-host");
    REQUIRE(vi.width > 0);
    std::vector<uint8_t> px((size_t)vi.width * vi.height * 4);
    CHECK(caliper_core_live_view_readback(core, "world", px.data(), px.size()) == 1);
    // Scene copy counters cover decoded arrays. The earlier cloud update can reach the viewer
    // before its replacement. The class table has no separate texture in the piece draw route.
    caliper_stats::ViewCopies vc{};
    CHECK(caliper_stats::view_copies(core, "world", &vc));
    const uint64_t array_bytes = (frame.size() + b.size() + 2 * a.size() + 12) * sizeof(float);
    CHECK(vc.total.bytes >= array_bytes);
    CHECK(vc.total.bytes <= array_bytes + a.size() * sizeof(float));
    CHECK(vc.total.bytes == sv->counts().bytes_total);
    CHECK(sv->counts().arrays_live == 5);

    // The four pieces must show their current resource versions: one line (32 + 8 + 12 bytes),
    // seven points (32 bytes each), and two arrows (32 bytes each, plus 12 bytes of info).
    uint64_t resource_bytes = 0;
    size_t resource_count = 0;
    CHECK(poll_until(core, [&] {
        resource_bytes = 0;
        resource_count = 0;
        const auto runtimes = sv->shape_runtimes();
        bool shown = runtimes.size() == 4;
        for (const auto* runtime : runtimes) {
            shown = shown && runtime->status().frames > 0;
            for (const auto& slot : runtime->internals().slots) {
                shown = shown && !slot.texture && slot.has_version && slot.shown &&
                        slot.drawn_serial == slot.serial && slot.shown->count == slot.count;
                resource_bytes += uint64_t(slot.count) * slot.layout.stride;
                ++resource_count;
            }
        }
        return shown;
    }));
    CHECK(resource_count == 7);
    CHECK(resource_bytes == (32 + 8 + 12) + 7 * 32 + (2 * 32 + 12));
    caliper_core_live_detach(core);
    guard.close();
}

// A view's status says "" when its last update succeeded (CaliperLiveViewStatus.error): a scene
// update the view refuses shows its reason, and the next one it applies clears it.
TEST_CASE("live/net: a scene view's error clears once an update applies again") {
    std::string no_gpu;
    CaliperCore* core = net_core(320, 240, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.add_scene();
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.count("world"); }) == 1; }));
    p.call([&](FakeProducer& f) {
        wire::SceneClear reset;
        reset.sub = f.sub_of.at("world");
        reset.view = "world";
        reset.seq = ++f.seq;
        reset.reset = true;
        reset.state = true;
        f.send(reset);
        // 2-D positions in a 3-D scene: the view refuses the batch.
        wire::SceneUpdate flat = f.scene_update("flat", CALIPER_NET_PART_POINTS, {}, false);
        const std::vector<float> xy = {0, 0, 1, 1};
        flat.arrays.clear();
        flat.arrays.push_back(wire::Section::make("positions", CALIPER_NET_DTYPE_F32, {2, 2}, xy.data(), xy.size() * 4));
        f.send(flat);
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return std::string(view_status(core, "world").error).find("flat") != std::string::npos; }));
    const uint64_t updates = view_status(core, "world").updates;
    p.call([&](FakeProducer& f) {
        f.send(f.scene_update("cloud", CALIPER_NET_PART_POINTS, {0, 0, 0, 1, 1, 1}, false));
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return view_status(core, "world").updates > updates; }));
    CHECK(std::string(view_status(core, "world").error).empty());
    caliper_core_live_detach(core);
    guard.close();
}

// The app's source: a paused scene view whose queue passes kSceneQueueMax subscribes again on the
// same sub, and the producer's new state is what the view shows once the display resumes.
TEST_CASE("live/net: a paused scene view whose queue passes its bound asks for the scene's state again") {
    std::string no_gpu;
    CaliperCore* core = net_core(320, 240, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.add_scene();
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.count("world"); }) == 1; }));
    const std::vector<float> frame = {-1, -1, -1, 1, 1, 1}, cloud = {0, 0, 0, 1, 0, 0};
    auto state = [&](const std::string& path, const char* part, const std::vector<float>& pos, bool is_static) {
        p.call([&](FakeProducer& f) {
            wire::SceneClear reset;
            reset.sub = f.sub_of.at("world");
            reset.view = "world";
            reset.seq = ++f.seq;
            reset.reset = true;
            reset.state = true;
            f.send(reset);
            wire::SceneUpdate u = f.scene_update(path, part, pos, is_static);
            u.state = true;
            f.send(u);
            return 0;
        });
    };
    state("", CALIPER_NET_PART_LINES, frame, true);
    caliper_live_views::SceneView* sv = nullptr;
    REQUIRE(poll_until(core, [&] {
        sv = caliper_live_views::scene_view(core, "world");
        return sv && sv->counts().batches == 1;
    }));
    const uint32_t sub = p.call([](FakeProducer& f) { return f.sub_of.at("world"); });
    caliper_core_live_set_paused(core, 1);
    p.call([&](FakeProducer& f) {
        for (size_t i = 0; i < caliper_live::kSceneQueueMax + 10; ++i) {
            wire::SceneClear c;
            c.sub = f.sub_of.at("world");
            c.view = "world";
            c.seq = ++f.seq;
            c.path = "c/" + std::to_string(i);
            f.send(c);
        }
        return 0;
    });
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.subscribes["world"]; }) == 2; }));
    CHECK(p.call([](FakeProducer& f) { return f.sub_of.at("world"); }) == sub);
    // The producer answers with the scene's state, which the view takes once the display resumes.
    state("cloud", CALIPER_NET_PART_POINTS, cloud, false);
    caliper_core_live_set_paused(core, 0);
    REQUIRE(poll_until(core, [&] {
        sv = caliper_live_views::scene_view(core, "world");
        return sv && sv->tree().find("cloud") &&
               sv->tree().batch(sv->tree().find("cloud"), caliper_scene::Primitive::Points) != nullptr;
    }));
    CHECK(sv->counts().batches == 1);   // the reset of the new state removed the frame
    caliper_core_live_detach(core);
    guard.close();
}

// The scene view reads a batch's colormap and flags as the integers they are: a flag far above
// the known ones keeps AUTO_VMIN (2^60 + 1 is not a double, and through one it loses bit 0), and
// a colormap id past 32 bits, or below 0, is no colormap.
TEST_CASE("live/net: a scene batch's colormap and flags are read as integers, whatever their size") {
    std::string no_gpu;
    CaliperCore* core = net_core(320, 240, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.add_scene();
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.count("world"); }) == 1; }));
    const std::vector<float> two = {0, 0, 0, 1, 1, 1};
    p.call([&](FakeProducer& f) {
        wire::SceneClear reset;
        reset.sub = f.sub_of.at("world");
        reset.view = "world";
        reset.seq = ++f.seq;
        reset.reset = true;
        reset.state = true;
        f.send(reset);
        Json stats = Json::array();
        for (double x : {5.0, 9.0, 0.0, 1.0, 0.0, 1.0, 0.0, 1.0}) stats.push(x);
        wire::SceneUpdate a = f.scene_update("auto", CALIPER_NET_PART_POINTS, two, false);
        a.params.set("flags", (uint64_t(1) << 60) | (uint64_t)CALIPER_NET_SNAP_AUTO_VMIN);
        a.params.set("vmin", 0.0);
        a.params.set("vmax", 1.0);
        a.params.set("stats", stats);
        f.send(a);
        wire::SceneUpdate big = f.scene_update("big", CALIPER_NET_PART_POINTS, two, false);
        big.params.set("colormap", (int64_t)((uint64_t(1) << 40) | 2u));
        f.send(big);
        wire::SceneUpdate neg = f.scene_update("negative", CALIPER_NET_PART_POINTS, two, false);
        neg.params.set("colormap", (int64_t)-2);
        f.send(neg);
        return 0;
    });
    caliper_live_views::SceneView* sv = nullptr;
    REQUIRE(poll_until(core, [&] {
        sv = caliper_live_views::scene_view(core, "world");
        return sv && sv->counts().batches == 3;
    }));
    using caliper_scene::Primitive;
    const caliper_scene::Batch* a = sv->tree().batch(sv->tree().find("auto"), Primitive::Points);
    const caliper_scene::Batch* big = sv->tree().batch(sv->tree().find("big"), Primitive::Points);
    const caliper_scene::Batch* neg = sv->tree().batch(sv->tree().find("negative"), Primitive::Points);
    REQUIRE((a && big && neg));
    CHECK(a->vmin == 5.0f);   // AUTO_VMIN: the producer's stats
    CHECK(a->vmax == 1.0f);   // fixed
    CHECK(big->colormap == 0u);
    CHECK(neg->colormap == 0u);
    caliper_core_live_detach(core);
    guard.close();
}
#endif  // CALIPER_HAVE_DRAW

// A scene view the core refuses for good (its name is taken by an embed v1.2 view) stops its
// subscription: the source unsubscribes and drops what still arrives, rather than queueing it
// until the queue's bound and subscribing again, over and over.
TEST_CASE("live/net: a scene view refused for good unsubscribes instead of queueing its messages") {
    std::string no_gpu;
    CaliperCore* core = net_core(320, 240, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    add_host_view(core, "world");
    FakeProducer p;
    p.add_scene();
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    REQUIRE(poll_until(core, [&] {
        return p.call([](FakeProducer& f) { return f.sub_of.count("world") + f.sub_of.count("loss"); }) == 2;
    }));
    REQUIRE(poll_until(core, [&] { return std::string(view_status(core, "world").error).find("taken") != std::string::npos; }));
    const uint32_t sub = p.call([](FakeProducer& f) { return f.sub_of.at("world"); });
    // What still arrives for it is dropped, past the queue's bound too, and asks for nothing.
    p.call([&](FakeProducer& f) {
        for (size_t i = 0; i < caliper_live::kSceneQueueMax + 10; ++i) {
            wire::SceneClear c;
            c.sub = sub;
            c.view = "world";
            c.seq = ++f.seq;
            c.path = "c/" + std::to_string(i);
            f.send(c);
        }
        f.append({1.0f});   // after them on the connection: once it arrives, so have they
        return 0;
    });
    // The one value is the only one that the producer appended.
    REQUIRE(poll_until(core, [&] { return view_status(core, "loss").series_total == 1; }));
    CHECK(p.call([](FakeProducer& f) { return f.subscribes["world"]; }) == 1);
    REQUIRE(poll_until(core, [&] {
        const auto un = p.call([](FakeProducer& f) { return f.unsubscribed; });
        return std::find(un.begin(), un.end(), sub) != un.end();
    }));
    caliper_core_live_detach(core);
    guard.close();
}
