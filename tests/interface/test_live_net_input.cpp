// The input of a live page over the network stream: clicks on the run bar, picks, camera drags, selections and the
// data view picker reach the script.
#include "../support/gpu_skip.h"
#include "../support/live_host_frame.h"
#include "../support/live_net_core.h"
#include "../support/live_net_producer.h"

#include "compute/live/live_source.h"
#include "protocol/net/wire.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_ui_driver.h"
#include "runtime/live/live_views_scene.h"

#include <caliper/embed.h>
#include <caliper/live.h>
#include <doctest/doctest.h>
#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

using namespace live_net_test;
namespace wire = caliper_net::wire;
using caliper_net::Json;

// Linked selection: a select event of a view whose axis indexes an item space
// carries `space` and `items` (wire protocol 3.1, "Selecting"): the source rows
// of a heatmap, the row ids of points, the steps of a series; a clear clears
// the space. The script's SELECTION then reaches the page with its details.
TEST_CASE("live/net: a select event names its item space and items, and the SELECTION comes back with details") {
    std::string no_gpu;
    CaliperCore* core = net_core(96, 64, &no_gpu);
    if (!core) CALIPER_SKIP_NO_GPU("no embeddable GPU: " << no_gpu);
    CoreGuard guard{core};
    FakeProducer p;
    p.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_SELECTION};
    p.welcome_control = false;   // a selection is not a control
    p.script31 = true;
    p.start();
    REQUIRE_MESSAGE(caliper_core_live_attach_url(core, p.url().c_str()) == 1, caliper_core_last_error(core));
    caliper_live::RunControls* rc = caliper_live_controls(core);
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.sub_of.size(); }) == 5; }));
    p.call([](FakeProducer& f) {
        f.heatmap(ramp(8, 4, 1.0f), 4, 8, 0, 0.0, 1.0, CALIPER_NET_SNAP_RAW);
        return 0;
    });
    // The one heatmap above is the only snapshot of this test.
    REQUIRE(poll_until(core, [&] { return view_status(core, "heat").updates == 1; }));
    // The item axes the views declared.
    REQUIRE(poll_until(core, [&] { return rc->item_axes().size() == 3; }));

    // Events as the view layer reports them, through the core's event sink.
    auto emit = [&](const char* view, const char* detail) {
        caliper_live_views::LiveEvent e;
        e.view = view;
        e.type = "select";
        e.detail = detail;
        REQUIRE(core->live_views);
        REQUIRE(core->live_views->events);
        core->live_views->events(e);
    };
    emit("heat", R"({"rows":[1,3],"cols":[0,8]})");
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.events.size(); }) == 1; }));
    REQUIRE(poll_until(core, [&] { return rc->details() != nullptr; }));
    const caliper_live::LinkedSelection* d = rc->details();
    CHECK(d->space == "samples");
    CHECK(d->view == "heat");
    CHECK(d->items == std::vector<uint64_t>{1, 2});
    CHECK(d->details.find("fields")->size() == 2);
    CHECK(d->details.find("values")->at(1).at(1).as_string() == "sample 2");

    emit("pts", R"({"indices":[0,1,2],"row_ids":[4,2,4]})");
    emit("loss", R"({"steps":[2,5]})");
    emit("hist", R"({"range":[0.0,1.0]})");   // no item space: unchanged
    emit("heat", "{}");                        // clears "samples"
    REQUIRE(poll_until(core, [&] { return p.call([](FakeProducer& f) { return f.events.size(); }) == 5; }));
    const auto ev = p.call([](FakeProducer& f) { return f.events; });
    auto items_of = [](const wire::Event& e) {
        std::vector<uint64_t> v;
        if (const Json* it = e.detail.find("items"))
            for (const Json& x : it->items()) v.push_back((uint64_t)x.as_double());
        return v;
    };
    CHECK(ev[0].detail.find("space")->as_string() == "samples");
    CHECK(ev[0].sub.has_value());
    CHECK(ev[0].data_view.is_object());
    CHECK(ev[1].detail.find("space")->as_string() == "samples");
    CHECK(items_of(ev[1]) == std::vector<uint64_t>{2, 4});
    CHECK(ev[1].detail.find("row_ids")->size() == 3);   // the view layer's keys stay
    CHECK(ev[2].detail.find("space")->as_string() == "step");
    CHECK(items_of(ev[2]) == std::vector<uint64_t>{2, 3, 4});
    CHECK(ev[3].detail.find("space") == nullptr);
    CHECK(ev[4].detail.find("space")->as_string() == "samples");
    CHECK(ev[4].detail.find("items")->size() == 0);
    REQUIRE(poll_until(core, [&] {
        for (const auto& s : rc->selections())
            if (s.space == "step" && s.items.size() == 3) return true;
        return false;
    }));
    // "samples" was cleared last; its details go with it.
    REQUIRE(poll_until(core, [&] {
        for (const auto& s : rc->selections())
            if (s.space == "samples") return s.items.empty();
        return false;
    }));
    CHECK(rc->details() == nullptr);
    guard.close();
}

// The run bar as the app draws it, driven by real ImGui input (live_ui_driver.h):
// clicks on Pause and on an action, a typed parameter value and a shift-drag
// across a heatmap reach the script, and the bar shows what the script echoes.
// Then, against a server that refuses controls, the same clicks send nothing
// while a selection still goes out.
TEST_CASE("live/app: clicks on the run bar and a shift-drag in a view reach the script; the bar shows its echo") {
    HostFrame host;
    if (!host.ok) CALIPER_SKIP_NO_GPU("no Metal device for the host's offscreen canvas");
    FakeProducer p;
    p.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_SELECTION};
    p.welcome_control = true;
    p.script31 = true;
    p.start();
    caliper_live::Attachment a;
    std::string err;
    REQUIRE_MESSAGE(a.attach_url(host.renderer.get(), p.url(), &err), err);
    REQUIRE(a.controls() != nullptr);
    // The heatmap's rows index "samples"; it needs pixels to be selected in.
    // The fake script's CONTROLS carry step 7, the step of its last change: the
    // bar names it only once the run is paused there.
    caliper_live::UiDriver driver("state running; bar running; click pause; state paused; bar paused; "
                                  "set lr 0.02; wait 5; click action:save; wait 5; select heat; wait 5");
    bool sent_heat = false;
    std::vector<std::string> steps;
    for (int i = 0; i < 3000 && !driver.done(); ++i) {
        if (!sent_heat && p.call([](FakeProducer& f) { return f.sub_of.count("heat"); })) {
            p.call([](FakeProducer& f) {
                f.heatmap(ramp(8, 4, 1.0f), 4, 8, 0, 0.0, 1.0, 0);   // with chrome: RAW views take no gestures
                return 0;
            });
            sent_heat = true;
        }
        host.frame(a, &driver);
        for (auto& line : driver.take_log()) steps.push_back(line);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    INFO("driver: " << driver.error());
    for (const auto& s : steps) INFO(s);
    REQUIRE(driver.done());
    REQUIRE(driver.error().empty());
    CHECK(std::find(steps.begin(), steps.end(), "bar shows 'running'") != steps.end());
    CHECK(std::find(steps.begin(), steps.end(), "bar shows 'paused at step 7'") != steps.end());
    caliper_live::RunControls* rc = a.controls();
    // Let the last echoes arrive.
    const auto echoes_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!(rc->details() && rc->action_result("save")) && std::chrono::steady_clock::now() < echoes_by) {
        host.frame(a, nullptr);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(rc->details());
    REQUIRE(rc->action_result("save"));
    const auto in = p.call([](FakeProducer& f) { return f.controls_in; });
    REQUIRE(in.size() == 3);
    CHECK(in[0].op == "pause");
    CHECK(in[1].op == "set");
    CHECK(*in[1].name == "lr");
    CHECK(in[1].value.as_double() == doctest::Approx(0.02));
    CHECK(in[2].op == "run");
    CHECK(*in[2].name == "save");
    // The echo: paused, the value confirmed, the action's result.
    CHECK(rc->state().run_state == "paused");
    CHECK(rc->state().params[0].value.as_double() == doctest::Approx(0.02));
    CHECK_FALSE(rc->param_waiting(rc->state().params[0]));
    REQUIRE(rc->action_result("save") != nullptr);
    CHECK(rc->action_result("save")->text == "saved checkpoint 1");
    // The shift-drag selected the top rows of "heat" in source indices.
    const auto ev = p.call([](FakeProducer& f) { return f.events; });
    const wire::Event* sel = nullptr;
    for (const auto& e : ev)
        if (e.type == "select" && e.view == "heat") sel = &e;
    REQUIRE(sel != nullptr);
    CHECK(sel->detail.find("space")->as_string() == "samples");
    REQUIRE(sel->detail.find("items")->size() >= 1);
    CHECK(sel->detail.find("items")->at(0).as_double() == 0.0);
    REQUIRE(rc->details() != nullptr);
    CHECK(rc->details()->space == "samples");
    CHECK(rc->details()->view == "heat");
    a.detach();
}

namespace {

// Three points on the x axis of the scene view "world", a tenth of a unit wide, the middle one at the
// bounds' centre, which the fitted orbit puts at the picture's centre; the producer sampled them, every
// tenth of 30 units.
constexpr double kDiscRadius = 0.12;   // the radius of each point's disc

void send_three_points(FakeProducer& p) {
    const std::vector<float> pos = {-1, 0, 0, 0, 0, 0, 1, 0, 0};
    p.call([&](FakeProducer& f) {
        wire::SceneClear reset;
        reset.sub = f.sub_of.at("world");
        reset.view = "world";
        reset.seq = ++f.seq;
        reset.reset = true;
        reset.state = true;
        f.send(reset);
        wire::SceneUpdate u = f.scene_update("cloud", CALIPER_NET_PART_POINTS, pos, false);
        u.params.set("radius", Json(kDiscRadius));
        u.items = std::string("units");
        Json ax = Json::object();
        ax.set("dim", "unit");
        ax.set("start", 0);
        ax.set("step", 1);
        ax.set("count", 30);
        ax.set("size", 3);
        Json axes = Json::array();
        axes.push(ax);
        u.axes = axes;
        f.send(u);
        return 0;
    });
}

}  // namespace

// A scene and a points view draw with the library pieces, which only a build with the builder part has.
#if defined(CALIPER_HAVE_DRAW)
// A scene view picks, hovers and selects through ImGui's input queue: a click on the point at the
// picture's centre reaches the script as a pick with its entity, index, row id through the batch's
// payload axes and world position; resting the pointer there sends a hover; a shift+alt drag around it
// selects it, with the batch's item space; the producer shares that selection back, and a selection of
// the same space from elsewhere highlights the batch's matching points.
TEST_CASE("live/app: a scene view's picks, hovers and selections reach the script, and linked selections highlight") {
    HostFrame host;
    if (!host.ok) CALIPER_SKIP_NO_GPU("no Metal device for the host's offscreen canvas");
    FakeProducer p;
    p.welcome_caps = {CALIPER_NET_CAP_SELECTION};
    p.script31 = true;
    p.add_scene();
    p.start();
    caliper_live::Attachment a;
    std::string err;
    REQUIRE_MESSAGE(a.attach_url(host.renderer.get(), p.url(), &err), err);
    auto frames_until = [&](const std::function<bool()>& done, caliper_live::UiDriver* d = nullptr) {
        for (int i = 0; i < 3000; ++i) {
            host.frame(a, d);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    REQUIRE(frames_until([&] { return p.call([](FakeProducer& f) { return f.sub_of.count("world"); }) == 1; }));
    send_three_points(p);
    caliper_live_views::SceneView* sv = nullptr;
    REQUIRE(frames_until([&] {
        sv = caliper_live_views::scene_view(a.core(), "world");
        return sv && sv->counts().batches == 1 && sv->has_target();
    }));
    caliper_live::UiDriver driver("hover world 0.5 0.5; wait 10; pick world 0.5 0.5; wait 10; rect world 0.4 0.4 0.6 0.6; wait 10");
    std::vector<std::string> steps;
    REQUIRE(frames_until([&] {
        for (auto& line : driver.take_log()) steps.push_back(line);
        return driver.done();
    }, &driver));
    for (const auto& st : steps) INFO(st);
    REQUIRE(driver.error().empty());
    auto event = [&](const char* type) {
        const auto ev = p.call([](FakeProducer& f) { return f.events; });
        for (const auto& e : ev)
            if (e.type == type && e.view == "world") return std::optional<wire::Event>(e);
        return std::optional<wire::Event>();
    };
    REQUIRE(frames_until([&] { return event("hover") && event("pick") && event("select"); }));
    // The hover and the pick: the middle point, index 1, source row 10 through the axes.
    for (const char* type : {"hover", "pick"}) {
        CAPTURE(type);
        const wire::Event e = *event(type);
        CHECK(e.detail.find("entity")->as_string() == "cloud");
        CHECK(e.detail.find("primitive")->as_string() == "points");
        CHECK(e.detail.find("index")->as_double() == 1.0);
        CHECK(e.detail.find("row_id")->as_double() == 10.0);
        REQUIRE(e.detail.find("position"));
        const Json& at = *e.detail.find("position");
        // The disc's centre is at the origin; the hit lies on the disc, facing the camera.
        CHECK(std::hypot(at.at(0).as_double(), at.at(1).as_double(), at.at(2).as_double()) <= kDiscRadius);
    }
    // The rectangle selected the middle point alone, with the batch's item space.
    const wire::Event sel = *event("select");
    const Json& ents = *sel.detail.find("entities");
    REQUIRE(ents.size() == 1);
    CHECK(ents.at(0).find("entity")->as_string() == "cloud");
    CHECK(ents.at(0).find("indices")->size() == 1);
    CHECK(ents.at(0).find("indices")->at(0).as_double() == 1.0);
    CHECK(ents.at(0).find("row_ids")->at(0).as_double() == 10.0);
    CHECK(sel.detail.find("space")->as_string() == "units");
    CHECK(sel.detail.find("items")->at(0).as_double() == 10.0);
    CHECK(sv->selected_count() == 1);
    REQUIRE(frames_until([&] { return sv->highlighted() == 1; }));
    // A selection of the same space from another view: units 0 and 20, the outer points, highlight
    // beside the view's own.
    p.call([&](FakeProducer& f) {
        wire::Selection other;
        other.space = "units";
        other.view = "table";
        other.items.push(Json(0));
        other.items.push(Json(20));
        f.send(other);
        return 0;
    });
    REQUIRE(frames_until([&] { return sv->highlighted() == 3; }));
    // The pointer at rest leaves the frame and completed pick unchanged.
    REQUIRE(frames_until([&] { return !sv->pick_pending(); }));
    const uint64_t frame = sv->generation();
    for (int i = 0; i < 20; ++i) host.frame(a, nullptr);
    CHECK(sv->generation() == frame);
    CHECK_FALSE(sv->pick_pending());
    a.detach();
}

namespace {

// The numbers of the view's orbit: target x, y, z, distance, azimuth and elevation.
std::vector<double> orbit_numbers(const caliper_live_views::SceneView& sv) {
    const caliper_scene::Orbit* o = std::get_if<caliper_scene::Orbit>(&sv.camera());
    if (!o) return {};
    return {o->target[0], o->target[1], o->target[2], o->distance, o->azimuth, o->elevation};
}
double camera_distance(const std::vector<double>& a, const std::vector<double>& b) {
    double d = 0;
    for (size_t k = 0; k < a.size() && k < b.size(); ++k) d += (a[k] - b[k]) * (a[k] - b[k]);
    return std::sqrt(d);
}

}  // namespace

// A scene view's camera follows the pointer from the first point of motion after a press
// (live/camera_drag.h), so a drag of a point a frame moves the camera on its first frame of motion
// and as far as the pointer went. A click, and a press that wobbles one point before its release,
// pick and put the camera back exactly; a drag that goes 30 points out and comes back within a
// point stays a drag.
TEST_CASE("live/app: a scene view's slow orbit and pans move the camera on their first frame of motion by the "
          "pointer's whole way; a click and a press that wobbles one point pick and put the camera back") {
    HostFrame host;
    if (!host.ok) CALIPER_SKIP_NO_GPU("no Metal device for the host's offscreen canvas");
    FakeProducer p;
    p.welcome_caps = {CALIPER_NET_CAP_SELECTION};
    p.script31 = true;
    p.add_scene();
    p.start();
    caliper_live::Attachment a;
    std::string err;
    REQUIRE_MESSAGE(a.attach_url(host.renderer.get(), p.url(), &err), err);
    auto frames_until = [&](const std::function<bool()>& done) {
        for (int i = 0; i < 3000; ++i) {
            host.frame(a, nullptr);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    REQUIRE(frames_until([&] { return p.call([](FakeProducer& f) { return f.sub_of.count("world"); }) == 1; }));
    send_three_points(p);
    caliper_live_views::SceneView* sv = nullptr;
    REQUIRE(frames_until([&] {
        sv = caliper_live_views::scene_view(a.core(), "world");
        return sv && sv->counts().batches == 1 && sv->has_target();
    }));
    const caliper_live_views::View* v = caliper_live_views::find(a.core(), "world");
    REQUIRE(v != nullptr);
    REQUIRE(v->geo_valid);
    const float cx = std::round(v->geo_area[0] + 0.5f * v->geo_area[2]);
    const float cy = std::round(v->geo_area[1] + 0.5f * v->geo_area[3]);
    const float view_h = v->geo_area[3];
    REQUIRE(!orbit_numbers(*sv).empty());
    ImGuiIO& io = ImGui::GetIO();
    auto frame = [&] { host.frame(a, nullptr); };

    // A click, then a press that moves one point before its release: each picks the middle point at the
    // picture's centre and leaves the camera.
    auto picks = [&] {
        int n = 0;
        for (const wire::Event& e : p.call([](FakeProducer& f) { return f.events; }))
            if (e.type == "pick" && e.view == "world") ++n;
        return n;
    };
    for (const int moved : {0, 1}) {
        CAPTURE(moved);
        const int before = picks();
        io.AddMousePosEvent(cx, cy);
        frame();
        const std::vector<double> cam = orbit_numbers(*sv);
        io.AddMouseButtonEvent(0, true);
        frame();
        if (moved) {
            io.AddMousePosEvent(cx + 1.0f, cy);
            frame();
            CHECK(orbit_numbers(*sv) != cam);   // the wobble turned the camera on its first point
        }
        io.AddMouseButtonEvent(0, false);
        frame();
        CHECK(orbit_numbers(*sv) == cam);   // and the click put it back exactly
        CHECK(frames_until([&] { return picks() == before + 1; }));
        // Past the double-click time, so that the next press is a click of its own.
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        for (int k = 0; k < 40; ++k) frame();
    }

    // A drag with each button from the centre, one point to the right each frame.
    constexpr int kMoves = 30;
    for (const int button : {0, 1, 2}) {
        CAPTURE(button);
        io.AddMousePosEvent(cx, cy);
        frame();
        const caliper_scene::ViewCamera before = sv->camera();
        io.AddMouseButtonEvent(button, true);
        frame();
        std::vector<std::vector<double>> cams = {orbit_numbers(*sv)};
        for (int k = 1; k <= kMoves; ++k) {
            io.AddMousePosEvent(cx + float(k), cy);
            frame();
            cams.push_back(orbit_numbers(*sv));
        }
        io.AddMouseButtonEvent(button, false);
        frame();
        int first = 0;
        std::vector<double> steps;
        for (int k = 1; k <= kMoves; ++k) {
            const double d = camera_distance(cams[size_t(k)], cams[size_t(k) - 1]);
            if (d > 0 && !first) first = k;
            if (d > 0) steps.push_back(d);
        }
        MESSAGE("button " << button << ": the camera first moved " << first - 1 << " frames after the first move");
        CHECK(first == 1);
        REQUIRE(steps.size() == std::size_t(kMoves));
        // camera_drag.h moves the camera from the first point of motion with no
        // dead-zone threshold; every 1-point step equals the analytic orbit/pan step
        // within float64 round-off.
        const double want_step = button == 0
            ? 0.01
            : 2.0 * std::get<caliper_scene::Orbit>(before).distance *
                  std::tan(caliper_scene::kOrbitFovY * 0.5) / double(view_h);
        for (size_t k = 0; k < steps.size(); ++k) {
            CAPTURE(k);
            CHECK(std::fabs(steps[k] - want_step) <= 64.0 * DBL_EPSILON);
        }
        // The same drag with no tolerance: a step of one point at each move.
        const caliper_scene::ViewCamera after = sv->camera();
        sv->camera() = before;
        for (int k = 0; k < kMoves; ++k) {
            if (button == 0) sv->orbit(1.0f, 0.0f);
            else sv->pan(1.0f, 0.0f, view_h);
        }
        const std::vector<double> want = orbit_numbers(*sv);
        sv->camera() = after;
        REQUIRE(want.size() == 6);
        for (size_t k = 0; k < 6; ++k) {
            CAPTURE(k);
            CHECK(cams.back()[k] == want[k]);
        }
        CHECK(orbit_numbers(*sv) == cams.back());   // a drag: the release keeps the camera
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        for (int k = 0; k < 40; ++k) frame();
    }

    // A drag 30 points out and 29 back: a drag, which picks nothing and keeps its camera.
    const int picked = picks();
    io.AddMousePosEvent(cx, cy);
    frame();
    const std::vector<double> out_from = orbit_numbers(*sv);
    io.AddMouseButtonEvent(0, true);
    frame();
    for (int k = 1; k <= 30; ++k) {
        io.AddMousePosEvent(cx + float(k), cy);
        frame();
    }
    for (int k = 29; k >= 1; --k) {
        io.AddMousePosEvent(cx + float(k), cy);
        frame();
    }
    io.AddMouseButtonEvent(0, false);
    for (int k = 0; k < 20; ++k) frame();
    CHECK(picks() == picked);
    CHECK(orbit_numbers(*sv) != out_from);
    // 30 steps of +0.01 and 29 of -0.01 leave one point of orbit within float64 round-off.
    CHECK(orbit_numbers(*sv)[4] == doctest::Approx(out_from[4] + 0.01).epsilon(64.0 * DBL_EPSILON));   // one point of orbit
    a.detach();
}

namespace {

// The scene's points cloud again, wider: an update without a reset, which grows the bounds.
void send_wider_cloud(FakeProducer& p, float half_width) {
    const std::vector<float> pos = {-half_width, 0, 0, 0, 0, 0, half_width, 0, 0};
    p.call([&](FakeProducer& f) {
        wire::SceneUpdate u = f.scene_update("cloud", CALIPER_NET_PART_POINTS, pos, false);
        u.params.set("radius", Json(0.12));
        f.send(u);
        return 0;
    });
}

}  // namespace

// New data that reframes a live scene during a click stays: the click undoes only its own wobble,
// leaves moved() false and the view following its data. Before the first motion the view frames
// the new data at once; after it the wobble holds the framing until the release, which puts the
// camera of the press back and frames the new data in the same frame.
TEST_CASE("live/app: new data that reframes a live scene during a click stays, and the view keeps following its data; "
          "a starting camera that arrives during a click applies") {
    HostFrame host;
    if (!host.ok) CALIPER_SKIP_NO_GPU("no Metal device for the host's offscreen canvas");
    FakeProducer p;
    p.welcome_caps = {CALIPER_NET_CAP_SELECTION};
    p.script31 = true;
    p.add_scene();
    p.start();
    caliper_live::Attachment a;
    std::string err;
    REQUIRE_MESSAGE(a.attach_url(host.renderer.get(), p.url(), &err), err);
    auto frames_until = [&](const std::function<bool()>& done) {
        for (int i = 0; i < 3000; ++i) {
            host.frame(a, nullptr);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    REQUIRE(frames_until([&] { return p.call([](FakeProducer& f) { return f.sub_of.count("world"); }) == 1; }));
    send_three_points(p);
    caliper_live_views::SceneView* sv = nullptr;
    REQUIRE(frames_until([&] {
        sv = caliper_live_views::scene_view(a.core(), "world");
        return sv && sv->counts().batches == 1 && sv->has_target();
    }));
    REQUIRE_FALSE(sv->moved());
    const caliper_live_views::View* v = caliper_live_views::find(a.core(), "world");
    REQUIRE(v != nullptr);
    const float cx = std::round(v->geo_area[0] + 0.5f * v->geo_area[2]);
    const float cy = std::round(v->geo_area[1] + 0.5f * v->geo_area[3]);
    ImGuiIO& io = ImGui::GetIO();
    auto frame = [&] { host.frame(a, nullptr); };
    auto angles = [&] {
        const std::vector<double> n = orbit_numbers(*sv);
        return std::vector<double>{n[4], n[5]};
    };
    auto distance = [&] { return orbit_numbers(*sv)[3]; };
    float half_width = 1.0f;
    for (const bool before_motion : {true, false}) {
        CAPTURE(before_motion);
        io.AddMousePosEvent(cx, cy);
        frame();
        const std::vector<double> press_angles = angles();
        const double press_distance = distance();
        io.AddMouseButtonEvent(0, true);
        frame();
        if (!before_motion) {
            io.AddMousePosEvent(cx + 1.0f, cy);
            frame();
        }
        half_width *= 2.0f;
        send_wider_cloud(p, half_width);
        if (before_motion) {
            REQUIRE(frames_until([&] { return distance() > press_distance * 1.2; }));   // framed at once
            io.AddMousePosEvent(cx + 1.0f, cy);
            frame();
        } else {
            for (int k = 0; k < 20; ++k) frame();
            CHECK(distance() < press_distance * 1.2);   // the wobble holds the framing
        }
        CHECK(angles() != press_angles);
        io.AddMouseButtonEvent(0, false);
        frame();
        REQUIRE(frames_until([&] { return distance() > press_distance * 1.2; }));
        CHECK(angles() == press_angles);
        CHECK_FALSE(sv->moved());
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        for (int k = 0; k < 40; ++k) frame();
    }
    // The view still follows its data.
    const double followed = distance();
    send_wider_cloud(p, half_width * 2.0f);
    CHECK(frames_until([&] { return distance() > followed * 1.2; }));
    CHECK_FALSE(sv->moved());
    // A starting camera that arrives during a click applies: before the first motion at once, after
    // it at the release, which a view that the wobble left moved would not do.
    for (const bool before_motion : {true, false}) {
        CAPTURE(before_motion);
        caliper_scene::StartingCamera start;
        start.form = caliper_scene::StartingCamera::Form::Orbit;
        start.azimuth_deg = before_motion ? 30.0 : -40.0;
        start.elevation_deg = before_motion ? 20.0 : 35.0;
        io.AddMousePosEvent(cx, cy);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        if (before_motion) {
            sv->set_starting(start);
            frame();
        }
        io.AddMousePosEvent(cx + 1.0f, cy);
        frame();
        if (!before_motion) {
            sv->set_starting(start);
            frame();
        }
        io.AddMouseButtonEvent(0, false);
        frame();
        const std::vector<double> got = angles();
        // starting_camera() sets azimuth and elevation from the same double expression.
        CHECK(got[0] == *start.azimuth_deg * caliper_scene::kPi / 180.0);
        CHECK(got[1] == *start.elevation_deg * caliper_scene::kPi / 180.0);
        CHECK_FALSE(sv->moved());
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        for (int k = 0; k < 40; ++k) frame();
    }
    a.detach();
}
#endif  // CALIPER_HAVE_DRAW

TEST_CASE("live/app: against a server that refuses controls the bar's clicks send nothing; a selection still goes") {
    HostFrame host;
    if (!host.ok) CALIPER_SKIP_NO_GPU("no Metal device for the host's offscreen canvas");
    FakeProducer p;
    p.welcome_caps = {CALIPER_NET_CAP_CONTROLS, CALIPER_NET_CAP_SELECTION};
    p.welcome_control = false;
    p.script31 = true;
    p.start();
    caliper_live::Attachment a;
    std::string err;
    REQUIRE_MESSAGE(a.attach_url(host.renderer.get(), p.url(), &err), err);
    bool sent_heat = false;
    const auto play = [&](const std::string& script) {
        caliper_live::UiDriver driver(script);
        for (int i = 0; i < 3000 && !driver.done(); ++i) {
            if (!sent_heat && p.call([](FakeProducer& f) { return f.sub_of.count("heat"); })) {
                p.call([](FakeProducer& f) {
                    f.heatmap(ramp(8, 4, 1.0f), 4, 8, 0, 0.0, 1.0, 0);   // with chrome: RAW views take no gestures
                    return 0;
                });
                sent_heat = true;
            }
            host.frame(a, &driver);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        INFO("driver: " << driver.error());
        REQUIRE(driver.done());
        REQUIRE(driver.error().empty());
        return driver.take_log();
    };
    const std::string refusal = " is disabled: the server does not let this viewer control (a hub needs --allow-control)";
    CHECK(play("state running; disabled pause; disabled step; disabled action:save") ==
          std::vector<std::string>{"run state running", "'pause'" + refusal, "'step'" + refusal, "'action:save'" + refusal});
    // A script does not act on a disabled control, but a person can still click it.
    for (const char* name : {"pause", "step", "action:save"}) {
        const auto box = caliper_live::bar_widgets().at(name);
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(0.5f * (box.x0 + box.x1), 0.5f * (box.y0 + box.y1));
        host.frame(a, nullptr);
        io.AddMouseButtonEvent(0, true);
        host.frame(a, nullptr);
        io.AddMouseButtonEvent(0, false);
        host.frame(a, nullptr);
    }
    play("select heat");
    caliper_live::RunControls* rc = a.controls();
    // The selection's details come back after the select event, so a control
    // sent before it would have reached the script by then.
    const auto details_by = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!rc->details() && std::chrono::steady_clock::now() < details_by) {
        host.frame(a, nullptr);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(rc->details());
    CHECK(p.call([](FakeProducer& f) { return f.controls_in.size(); }) == 0);
    CHECK(rc->state().run_state == "running");
    CHECK(rc->why_not(CALIPER_NET_OP_PAUSE).find("does not let this viewer control") != std::string::npos);
    CHECK(rc->counts().sent == 0);
    REQUIRE(rc->details() != nullptr);
    CHECK(rc->details()->space == "samples");
    a.detach();
}

// The data view picker under a view's header, clicked through ImGui's input
// queue as the run bar is: a heatmap of attention maps (head x query x key)
// shows one head; picking another head, then "all" heads, sends VIEW_REQUEST
// with the data view the menus describe, and the producer's resolved data
// view and the snapshots of its new shape (a 2 x 2 mosaic of the heads) arrive
// in the view.
TEST_CASE("live/app: the data view picker changes the head of an attention map, and the new shape arrives") {
    HostFrame host;
    if (!host.ok) CALIPER_SKIP_NO_GPU("no Metal device for the host's offscreen canvas");
    FakeProducer p;
    p.add_attention();
    p.start();
    caliper_live::Attachment a;
    std::string err;
    REQUIRE_MESSAGE(a.attach_url(host.renderer.get(), p.url(), &err), err);
    auto frames_until = [&](const std::function<bool()>& done, caliper_live::UiDriver* d = nullptr) {
        for (int i = 0; i < 3000; ++i) {
            host.frame(a, d);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    REQUIRE(frames_until([&] { return p.call([](FakeProducer& f) { return f.sub_of.count("attn"); }) == 1; }));
    p.call([](FakeProducer& f) {
        f.attention(FakeProducer::attn_default());
        return 0;
    });
    CaliperViewInfo vi{};
    vi.struct_size = sizeof vi;
    const bool shown = frames_until([&] { return caliper_core_view_info(a.core(), "attn", &vi) == 1 && vi.height == 8; });
    INFO("attn: updates " << view_status(a.core(), "attn").updates << ", error " << view_status(a.core(), "attn").error
                          << ", info " << vi.width << "x" << vi.height);
    REQUIRE(shown);
    CHECK(vi.width == 6);
    // The menus: one per dimension (a heatmap keeps two of three), no source menu.
    REQUIRE(frames_until([&] { return caliper_live::bar_widgets().count("picker:attn:head") == 1; }));
    CHECK(caliper_live::bar_widgets().count("picker:attn:query") == 1);
    CHECK(caliper_live::bar_widgets().count("picker:attn:source") == 0);

    caliper_live::UiDriver pick("click picker:attn:head; wait 3; click picker:attn:head=2; wait 3");
    REQUIRE(frames_until([&] { return pick.done(); }, &pick));
    INFO("driver: " << pick.error());
    REQUIRE(pick.error().empty());
    REQUIRE(frames_until([&] { return p.call([](FakeProducer& f) { return f.view_requests.size(); }) == 1; }));
    wire::ViewRequest vr = p.call([](FakeProducer& f) { return f.view_requests[0]; });
    CHECK(vr.view == "attn");
    CHECK(vr.data_view.find("source")->as_string() == "src");
    int64_t head = -1;
    REQUIRE(vr.data_view.find("index")->find("head")->get_i64(&head));
    CHECK(head == 2);
    CHECK(vr.data_view.find("tile") == nullptr);
    caliper_live::Source* src = caliper_live_stream(a.core());
    const uint64_t key = caliper_live_view_key(a.core(), "attn");
    Json resolved, offer;
    REQUIRE(frames_until([&] {
        return src->data_view_of(key, &resolved, &offer) && resolved.find("index") &&
               resolved.find("index")->find("head") && resolved.find("index")->find("head")->as_double() == 2.0;
    }));

    // All heads: the heatmap keeps three dims, so the first becomes the mosaic.
    caliper_live::UiDriver all("click picker:attn:head; wait 3; click picker:attn:head=all; wait 3");
    REQUIRE(frames_until([&] { return all.done(); }, &all));
    REQUIRE(all.error().empty());
    REQUIRE(frames_until([&] { return p.call([](FakeProducer& f) { return f.view_requests.size(); }) == 2; }));
    vr = p.call([](FakeProducer& f) { return f.view_requests[1]; });
    REQUIRE(vr.data_view.find("tile") != nullptr);
    CHECK(vr.data_view.find("tile")->as_string() == "head");
    CHECK(vr.data_view.find("index")->find("head") == nullptr);
    p.call([vr](FakeProducer& f) {
        f.attention(vr.data_view);
        return 0;
    });
    REQUIRE(frames_until([&] { return caliper_core_view_info(a.core(), "attn", &vi) == 1 && vi.height == 16; }));
    CHECK(vi.width == 12);
    REQUIRE(frames_until([&] { return src->data_view_of(key, &resolved, &offer) && resolved.find("tile"); }));
    // The view's payload map now names the mosaic's tile axis.
    const caliper_live_views::View* v = caliper_live_views::find(a.core(), "attn");
    REQUIRE(v != nullptr);
    CHECK(v->map.tile_cols == 2);
    a.detach();
}
