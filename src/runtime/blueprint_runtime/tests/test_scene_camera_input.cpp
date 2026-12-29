// A camera press in a scene panel (live/camera_drag.h).
// The camera follows the pointer from the first point of motion after a press, for the orbit of the
// left button and the pans of the right and middle buttons, so a drag of a point a frame moves the
// camera on its first frame of motion and as far as the pointer went. The release decides the click:
// a press whose pointer stayed within 2 points of it puts the camera back exactly as it was at the
// press and picks the item under the press point, and a drag that went farther stays a drag, also
// when it comes back to its start. A double click's fit stays, a resting finger's jitter leaves no
// drift, a pick in flight survives the next drag, and a control over the picture takes its own press.
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/component_kit.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/scene/camera.h"

#include "runtime/blueprint_runtime/tests/arcs_test_panel.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/entity_test_scene.h"

#include <core/session/event.h>
#include <core/session/events.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using namespace blueprint_test;
using caliper_host::BlueprintLayoutPanel;
using caliper_host::BlueprintOffscreen;
using caliper_host::BlueprintPanelSource;
using caliper_host::BlueprintRuntime;

namespace {

// The numbers of the view's orbit: target x, y, z, distance, azimuth and elevation.
std::vector<double> orbit_numbers(const caliper_live_views::SceneView& view) {
    const caliper_scene::Orbit* o = std::get_if<caliper_scene::Orbit>(&view.camera());
    if (!o) return {};
    return {o->target[0], o->target[1], o->target[2], o->distance, o->azimuth, o->elevation};
}

// Queues input into the canvas's context and draws one frame of the panel, with no read back.
struct PanelInput {
    ArcsPanel& p;
    void operator()(const std::function<void(ImGuiIO&)>& fn) const {
        p.c->with_context([&] { fn(ImGui::GetIO()); });
        std::string why;
        REQUIRE_MESSAGE(p.c->render(1, [&](const ImRect& area) { p.rt->draw(area, p.c->look()); }, nullptr, &why), why);
    }
    void frame() const { (*this)([](ImGuiIO&) {}); }
    void move(float x, float y) const { (*this)([&](ImGuiIO& io) { io.AddMousePosEvent(x, y); }); }
    void button(int b, bool down) const { (*this)([&](ImGuiIO& io) { io.AddMouseButtonEvent(b, down); }); }
    // The pointer leaves, and the frames pass the double-click time, so that the next press is a
    // click of its own.
    void rest() const {
        move(-FLT_MAX, -FLT_MAX);
        for (int k = 0; k < 40; ++k) frame();
    }
};

int pick_events(const ArcsPanel& p) {
    int n = 0;
    for (const caliper_builder::Event& e : p.events.got) n += e.kind == caliper_builder::EventKind::pick;
    return n;
}

// The panel's picture rectangle and its centre, in whole points.
struct PanelRect {
    float r[4] = {0, 0, 0, 0};
    float cx = 0, cy = 0;
    explicit PanelRect(ArcsPanel& p) {
        REQUIRE(p.rt->scene_rect("world", r));
        cx = std::round(r[0] + 0.5f * r[2]);
        cy = std::round(r[1] + 0.5f * r[3]);
    }
};

// ImGui accepts whole points. Map both ends of a one-point wobble to the
// render target independently, as draw_scene_view_in_rect does for the press.
struct ArcPress {
    float x, y;
    bool vertical;
    std::uint32_t item;
};

std::optional<ArcPress> adjacent_items(caliper_live_views::SceneView& view, const PanelRect& pr) {
    const ArcPixels pixels(view);
    const float kx = float(pixels.width) / pr.r[2], ky = float(pixels.height) / pr.r[3];
    auto at = [&](float x, float y) { return pixels.item((x - pr.r[0]) * kx, (y - pr.r[1]) * ky); };
    for (const bool vertical : {false, true}) {
        const float dx = vertical ? 0 : 1, dy = vertical ? 1 : 0;
        for (float y = std::ceil(pr.r[1]); y + dy < pr.r[1] + pr.r[3]; ++y)
            for (float x = std::ceil(pr.r[0]); x + dx < pr.r[0] + pr.r[2]; ++x) {
                const auto press = at(x, y);
                if (!press) continue;
                const auto wobble = at(x + dx, y + dy);
                if (wobble && *wobble != *press) return ArcPress{x, y, vertical, *press};
            }
    }
    return {};
}

// A change of the camera from outside during a click stays, and the click undoes only its own
// wobble: camera.set.
struct EntityPanel {
    BlueprintOffscreen* c;
    Source source;
    Events events;
    std::unique_ptr<BlueprintRuntime> rt;
    explicit EntityPanel(BlueprintOffscreen* canvas) : c(canvas) {
        c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
        rt->set_scene_layer(canvas_layer(c));
        rt->set_source(&source);
        rt->set_instruments(&events, nullptr);
        rt->set_blueprint(parse(kBlueprint));
        render(1200, 520, [&](const ImRect& area) { rt->draw(area, c->look()); }, 4);
    }
    ~EntityPanel() {
        c->with_context([&] { rt.reset(); });
    }
    void input(const std::function<void(ImGuiIO&)>& fn) {
        c->with_context([&] { fn(ImGui::GetIO()); });
        std::string why;
        REQUIRE_MESSAGE(c->render(1, [&](const ImRect& area) { rt->draw(area, c->look()); }, nullptr, &why), why);
    }
    void frames(int n) {
        for (int k = 0; k < n; ++k) input([](ImGuiIO&) {});
    }
};

// A 3-D points panel's box, which ImPlot3D turns with a right drag from the first point: a right
// press that wobbles a point puts the turn of its press back at its release, and the page's menu
// rule takes the box for a camera's picture (camera_area); a right drag of 3 points keeps its turn.
struct CloudSource : BlueprintPanelSource {
    PanelData resolve(const blueprint::Blueprint&, std::string_view) override {
        std::vector<float> pos;
        for (int i = 0; i < 64; ++i) pos.insert(pos.end(), {float(i % 4), float((i / 4) % 4), float(i / 16)});
        return data({f32("positions", "w", {64, 3}, pos)}, blueprint::Primitive::points);
    }
    uint64_t revision() const override { return 1; }
    uint64_t generation(const blueprint::Blueprint&, std::string_view) override { return 1; }
};

}  // namespace

TEST_CASE("programs: a press and motion in one batch move and draw the camera in that frame" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    const PanelRect pr(p);
    const PanelInput in{p};
    for (const int button : {0, 1, 2}) {
        CAPTURE(button);
        in.move(pr.cx, pr.cy);
        const auto before = orbit_numbers(*view);
        in([&](ImGuiIO& io) {
            io.AddMouseButtonEvent(button, true);
            io.AddMousePosEvent(pr.cx + 1, pr.cy);
        });
        CHECK(orbit_numbers(*view) != before);
        CHECK(view->drawn_camera_text() == camera_now(*view));
        const auto after = orbit_numbers(*view);
        in.frame();
        CHECK(orbit_numbers(*view) == after);
        in.button(button, false);
        CHECK(orbit_numbers(*view) == before);
        in.rest();
    }
}

TEST_CASE("programs: a press and release in one batch pick the arc under the press" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    const PanelRect pr(p);
    const PanelInput in{p};
    const auto press = adjacent_items(*view, pr);
    REQUIRE(press);
    const float x = press->x, y = press->y;
    const bool vertical = press->vertical;
    const std::uint32_t item = press->item;
    for (const bool wobble : {false, true}) {
        CAPTURE(wobble);
        p.events.got.clear();
        in.move(x, y);
        const auto before = orbit_numbers(*view);
        in([&](ImGuiIO& io) {
            io.AddMouseButtonEvent(0, true);
            if (wobble) io.AddMousePosEvent(x + (vertical ? 0 : 1), y + (vertical ? 1 : 0));
            io.AddMouseButtonEvent(0, false);
        });
        c->with_context([&] {
            CHECK(ImGui::GetIO().MouseClicked[0]);
            const auto* scene = caliper_host::last_drawn_component_host();
            REQUIRE(scene != nullptr);
            caliper_ui::UiPieceContextScope piece(*scene);
            CHECK(ImGui::IsMouseClicked(0));
        });
        CHECK(pick_events(p) == 0);
        CHECK((orbit_numbers(*view) != before) == wobble);
        in.frame();
        c->with_context([&] {
            CHECK(ImGui::GetIO().MouseReleased[0]);
            const auto* scene = caliper_host::last_drawn_component_host();
            REQUIRE(scene != nullptr);
            caliper_ui::UiPieceContextScope piece(*scene);
            CHECK(ImGui::IsMouseReleased(0));
        });
        CHECK(orbit_numbers(*view) == before);
        while (!p.pick_event()) in.frame();
        REQUIRE(p.pick_event() != nullptr);
        CHECK(pick_events(p) == 1);
        CHECK(p.pick_event()->fields.value("program", std::string()) == "tower_arcs");
        CHECK(p.pick_event()->fields.value("item", std::uint32_t(0xffffffffu)) == item);
        in.rest();
    }
}

TEST_CASE("programs: a click in a scene panel with a point of wobble puts the camera back exactly and picks the item "
          "under its press, at its release" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    const PanelRect pr(p);
    const PanelInput in{p};
    // Two arcs next to each other: the press on the one, the wobble of one point onto the other.
    const float kx = float(view->width()) / pr.r[2];
    REQUIRE(std::fabs(kx - std::round(kx)) < 1e-3f);
    const auto press = adjacent_items(*view, pr);
    REQUIRE(press);
    const auto [x, y, vertical, item] = *press;
    const float wx = vertical ? x : x + 1.0f, wy = vertical ? y + 1.0f : y;
    for (const int button : {0, 1, 2}) {
        CAPTURE(button);
        p.events.got.clear();
        in.move(x, y);
        const std::vector<double> cam = orbit_numbers(*view);
        const bool moved = view->moved();
        in.button(button, true);
        in.move(wx, wy);
        CHECK(orbit_numbers(*view) != cam);   // the wobble moved the camera on its first point
        for (int k = 0; k < 5; ++k) in.frame();
        CHECK(pick_events(p) == 0);   // no pick while the button is held
        in.button(button, false);
        CHECK(orbit_numbers(*view) == cam);   // exactly the camera of the press
        CHECK(view->moved() == moved);
        if (button == 0) {
            while (!p.pick_event()) in.frame();
            REQUIRE(p.pick_event() != nullptr);
            CHECK(p.pick_event()->fields.value("program", std::string()) == "tower_arcs");
            CHECK(p.pick_event()->fields.value("item", std::uint32_t(0xffffffffu)) == item);   // the press's item
        } else {
            CHECK_FALSE(view->pick_pending());
            CHECK(pick_events(p) == 0);
        }
        CHECK(orbit_numbers(*view) == cam);
        in.rest();
    }
}

TEST_CASE("programs: a drag in a scene panel that goes 30 points out and comes back within a point stays a drag" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    const PanelRect pr(p);
    const PanelInput in{p};
    for (const int button : {0, 1}) {
        CAPTURE(button);
        p.events.got.clear();
        in.move(pr.cx, pr.cy);
        const caliper_scene::ViewCamera before = view->camera();
        const std::vector<double> cam = orbit_numbers(*view);
        in.button(button, true);
        for (int k = 1; k <= 30; ++k) in.move(pr.cx + float(k), pr.cy);
        for (int k = 29; k >= 1; --k) in.move(pr.cx + float(k), pr.cy);
        in.button(button, false);
        for (int k = 0; k < 8; ++k) in.frame();
        CHECK(pick_events(p) == 0);
        const std::vector<double> got = orbit_numbers(*view);
        CHECK(got != cam);   // not put back
        // The camera went 30 points out and 29 back: one point from the press.
        const caliper_scene::ViewCamera after = view->camera();
        view->camera() = before;
        if (button == 0) view->orbit(1.0f, 0.0f);
        else view->pan(1.0f, 0.0f, pr.r[3]);
        const std::vector<double> want = orbit_numbers(*view);
        view->camera() = after;
        for (std::size_t k = 0; k < 6; ++k) {
            CAPTURE(k);
            CHECK(got[k] == doctest::Approx(want[k]).epsilon(1e-6));
        }
        in.rest();
    }
}

TEST_CASE("programs: a double click in a scene panel fits, and the release of its wobbling second press keeps the fit" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    const PanelRect pr(p);
    const PanelInput in{p};
    // A pan away first, so that the fit moves the camera.
    in.move(pr.cx, pr.cy);
    in.button(1, true);
    for (int k = 1; k <= 40; ++k) in.move(pr.cx + float(k), pr.cy);
    in.button(1, false);
    in.rest();
    const caliper_scene::ViewCamera panned = view->camera();
    view->fit();
    const std::vector<double> fitted = orbit_numbers(*view);
    view->camera() = panned;
    REQUIRE(fitted != orbit_numbers(*view));
    // Two clicks within the double-click time; the second press wobbles a point before its release.
    in.move(pr.cx, pr.cy);
    in.button(0, true);
    in.button(0, false);
    in.button(0, true);
    CHECK(orbit_numbers(*view) == fitted);   // the second press fits
    in.move(pr.cx + 1.0f, pr.cy);
    CHECK(orbit_numbers(*view) != fitted);
    in.button(0, false);
    CHECK(orbit_numbers(*view) == fitted);   // its release puts back the fit, not the camera before it
    in.rest();
    CHECK(orbit_numbers(*view) == fitted);
}

TEST_CASE("programs: a resting finger's jitter on a scene panel moves the camera only while it rests, with no drift" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    const PanelRect pr(p);
    const PanelInput in{p};
    in.move(pr.cx, pr.cy);
    const std::vector<double> start = orbit_numbers(*view);
    // A trackpad's sub-point jitter, which never comes back to the press exactly.
    const float jitter[][2] = {{0.25f, 0.0f}, {0.5f, -0.25f}, {0.75f, 0.25f}, {0.25f, 0.5f}, {-0.25f, 0.25f},
                               {-0.5f, -0.5f}, {1.0f, 0.75f}, {0.5f, 1.25f}, {0.75f, 0.5f}, {0.25f, 0.25f}};
    for (const int button : {0, 1, 0, 1, 0}) {
        CAPTURE(button);
        in.move(pr.cx, pr.cy);
        in.button(button, true);
        bool wobbled = false;
        for (int k = 0; k < 20; ++k) {
            in.move(pr.cx + jitter[k % 10][0], pr.cy + jitter[k % 10][1]);
            wobbled = wobbled || orbit_numbers(*view) != start;
        }
        CHECK(wobbled);
        in.button(button, false);
        CHECK(orbit_numbers(*view) == start);
        in.rest();
    }
    CHECK(orbit_numbers(*view) == start);
}

TEST_CASE("entities: camera.set during a click stays, and the click's wobble after it goes" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    EntityPanel p(c);
    caliper_live_views::SceneView* view = p.rt->entity_view("world");
    REQUIRE(view != nullptr);
    float r[4];
    REQUIRE(p.rt->scene_rect("world", r));
    const float cx = std::round(r[0] + 0.5f * r[2]), cy = std::round(r[1] + 0.5f * r[3]);
    const caliper_scene::Orbit* now = std::get_if<caliper_scene::Orbit>(&view->camera());
    REQUIRE(now != nullptr);
    caliper_scene::Orbit set = *now;
    set.azimuth += 0.7;
    set.elevation = 0.3;
    set.distance *= 1.5;
    p.input([&](ImGuiIO& io) { io.AddMousePosEvent(cx, cy); });
    p.input([](ImGuiIO& io) { io.AddMouseButtonEvent(1, true); });
    p.input([&](ImGuiIO& io) { io.AddMousePosEvent(cx + 1.0f, cy); });
    REQUIRE(view->set_orbit(set));   // as camera.set does, between frames
    const std::vector<double> want = orbit_numbers(*view);
    p.input([&](ImGuiIO& io) { io.AddMousePosEvent(cx + 1.0f, cy + 1.0f); });
    CHECK(orbit_numbers(*view) != want);
    p.input([](ImGuiIO& io) { io.AddMouseButtonEvent(1, false); });
    CHECK(orbit_numbers(*view) == want);
    CHECK(view->moved());   // as camera.set leaves it
}

TEST_CASE("programs: a drag that starts while a click's pick is in flight moves the camera from its first point, and "
          "the click's pick still answers with the item under it" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    const PanelRect pr(p);
    const PanelInput in{p};
    const auto press = adjacent_items(*view, pr);
    REQUIRE(press);
    const float x = press->x, y = press->y;
    const std::uint32_t item = press->item;
    p.events.got.clear();
    in.move(x, y);
    in.button(0, true);
    in.button(0, false);   // the click asks its pick
    bool down = false, pending = false;
    REQUIRE(p.rt->scene_gesture("world", &down, &pending));
    MESSAGE("the click's pick is " << std::string(pending ? "in flight" : "answered") << " when the drag's press comes");
    // The middle button, so that the press is no second click of a double click.
    in.button(2, true);
    REQUIRE(p.rt->scene_gesture("world", &down, &pending));
    MESSAGE("the click's pick is " << std::string(pending ? "in flight" : "answered")
                                   << " when the drag's first move comes");
    const std::vector<double> pressed = orbit_numbers(*view);
    in.move(x + 1.0f, y);
    CHECK(orbit_numbers(*view) != pressed);   // the first point moved the camera
    for (int k = 2; k <= 30; ++k) in.move(x + float(k), y);
    in.button(2, false);
    for (int k = 0; k < 8; ++k) in.frame();
    REQUIRE(pick_events(p) == 1);   // the click's, and none of the drag
    CHECK(p.pick_event()->fields.value("item", std::uint32_t(0xffffffffu)) == item);
    CHECK(orbit_numbers(*view) != pressed);
}

TEST_CASE("programs: a press on a control in a child window over a scene panel's picture moves no camera" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    const PanelRect pr(p);
    const PanelInput in{p};
    // A button over the middle of the picture, in a child window of its own that the page's overlay
    // draws after the panel's content, as the blueprint's controls are drawn.
    bool active = false;
    p.rt->set_overlay([&](const caliper_host::BlueprintPanelFrame& f) {
        if (f.id != "world") return;
        ImGui::SetCursorScreenPos(ImVec2(pr.cx - 40.0f, pr.cy - 20.0f));
        if (ImGui::BeginChild("##overlay.child", ImVec2(80.0f, 40.0f), ImGuiChildFlags_None,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::Button("##overlay.control", ImVec2(80.0f, 40.0f));
            active = active || ImGui::IsItemActive();
        }
        ImGui::EndChild();
    });
    in.frame();   // Dear ImGui hovers a window from the frame after the one that first draws it.
    in.move(pr.cx, pr.cy);
    in.frame();
    const std::vector<double> cam = orbit_numbers(*view);
    in.button(0, true);
    for (int k = 1; k <= 30; ++k) in.move(pr.cx + float(k), pr.cy);
    in.button(0, false);
    in.frame();
    CHECK(active);
    CHECK(orbit_numbers(*view) == cam);
    CHECK_FALSE(view->pick_pending());
    CHECK(pick_events(p) == 0);
    in.rest();
    // Beside the control the picture orbits.
    in.move(pr.cx - 80.0f, pr.cy);
    in.frame();
    in.button(0, true);
    in.move(pr.cx - 79.0f, pr.cy);
    CHECK(orbit_numbers(*view) != cam);
    in.button(0, false);
    in.rest();
    p.rt->set_overlay({});
}

TEST_CASE("points3d: a right press that wobbles a point puts the box's turn back; a right drag of 3 points keeps it" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    CloudSource source;
    const blueprint::Blueprint s = one_panel("[[source]]\nid = \"w\"\ncatalog = \"tensor:w\"",
                                   "primitive = \"points\"\nbind = { positions = \"w\" }");
    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_source(&source);
    rt->set_blueprint(s);
    auto draw = [&](const ImRect& area) { rt->draw(area, c->look()); };
    // Draw until the box publishes its turn.
    for (double first[4]; !rt->points_turn("p", first);) {
        render(1000, 600, draw, 1);
        REQUIRE(rt->prepared("p"));
        REQUIRE(rt->prepared("p")->state.ready());
    }
    auto frame = [&](const std::function<void(ImGuiIO&)>& fn) {
        c->with_context([&] { fn(ImGui::GetIO()); });
        std::string why;
        REQUIRE_MESSAGE(c->render(1, draw, nullptr, &why), why);
    };
    auto turn = [&] {
        std::vector<double> q(4);
        REQUIRE(rt->points_turn("p", q.data()));
        return q;
    };
    // Dear ImGui joins two presses into a double click within MouseDoubleClickTime (0.30 s) of the canvas
    // clock, which each frame advances by 1/60 s. 40 frames pass that time, as in PanelInput::rest().
    auto past_double_click = [&] {
        for (int k = 0; k < 40; ++k) frame([](ImGuiIO&) {});
    };
    // The box turns at each frame of an animation. It is still after a frame that leaves its turn the same.
    auto until_still = [&] {
        for (std::vector<double> last; last != turn();) {
            last = turn();
            frame([](ImGuiIO&) {});
        }
    };
    REQUIRE(rt->layout().panels.size() == 1);
    const BlueprintLayoutPanel& lp = rt->layout().panels[0];
    const float cx = std::round(lp.rect.x + 0.5f * lp.rect.w), cy = std::round(lp.rect.y + 0.55f * lp.rect.h);
    CHECK(rt->camera_area("p", cx, cy));
    CHECK_FALSE(rt->camera_area("p", lp.rect.x - 10.0f, cy));
    frame([&](ImGuiIO& io) { io.AddMousePosEvent(cx, cy); });
    const std::vector<double> press = turn();
    // A right press that wobbles one point: the box turns on that point, and its release puts the
    // turn of the press back.
    frame([](ImGuiIO& io) { io.AddMouseButtonEvent(1, true); });
    frame([&](ImGuiIO& io) { io.AddMousePosEvent(cx + 1.0f, cy); });
    CHECK(turn() != press);
    frame([](ImGuiIO& io) { io.AddMouseButtonEvent(1, false); });
    CHECK(turn() == press);
    past_double_click();
    CHECK(turn() == press);
    // A right drag of 3 points keeps its turn.
    frame([&](ImGuiIO& io) { io.AddMousePosEvent(cx, cy); });
    frame([](ImGuiIO& io) { io.AddMouseButtonEvent(1, true); });
    for (int k = 1; k <= 3; ++k) frame([&](ImGuiIO& io) { io.AddMousePosEvent(cx + float(k), cy); });
    const std::vector<double> turned = turn();
    CHECK(turned != press);
    frame([](ImGuiIO& io) { io.AddMouseButtonEvent(1, false); });
    CHECK(turn() == turned);
    // A double right click starts the box's own animation (a reset, or a turn onto a plane), which
    // its second release keeps: the box does not jump back to the turn before the double click.
    past_double_click();
    const std::vector<double> before_double = turn();
    frame([](ImGuiIO& io) { io.AddMouseButtonEvent(1, true); });
    frame([](ImGuiIO& io) { io.AddMouseButtonEvent(1, false); });
    frame([](ImGuiIO& io) { io.AddMouseButtonEvent(1, true); });
    until_still();
    const std::vector<double> animated = turn();
    CHECK(animated != before_double);
    frame([](ImGuiIO& io) { io.AddMouseButtonEvent(1, false); });
    CHECK(turn() == animated);
    until_still();
    CHECK(turn() == animated);
    c->with_context([&] { rt.reset(); });
}
