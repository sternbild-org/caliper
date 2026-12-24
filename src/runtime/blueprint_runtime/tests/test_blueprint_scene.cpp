// The instruments of the blueprint runtime (design/instruments.md) without a
// window: the events of a scene panel's picks and selections, and the test
// seam that asks for a pick.
#include "protocol/env_gen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/live/live_views_scene.h"   // scene_path_matches

#include <core/session/events.h>
#include <core/blueprint/format.h>

#include <doctest/doctest.h>

#include <fstream>
#include <sstream>

using namespace caliper_host;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

TEST_CASE("scene panel: a pick becomes a pick event with the panel id and the scene as its view") {
    caliper_builder::Event ev;
    const std::string detail =
        R"({"entity": "modules", "primitive": "boxes", "index": 2, "row_id": 2, "position": [0.0, 2.0, 0.0]})";
    REQUIRE(blueprint_scene_event("pick", "world", "model", detail, {}, &ev));
    CHECK(ev.kind == caliper_builder::EventKind::pick);
    CHECK(ev.panel == "world");
    CHECK(ev.view == "model");
    CHECK(ev.origin == "ui");
    CHECK(ev.fields == json::parse(detail));
}

TEST_CASE("scene panel: a selection, and a cleared selection, become select events") {
    caliper_builder::Event ev;
    const std::string detail =
        R"({"entities": [{"entity": "modules", "primitive": "boxes", "indices": [0, 1], "row_ids": [0, 1]}], "truncated": false})";
    REQUIRE(blueprint_scene_event("select", "world", "model", detail, {}, &ev));
    CHECK(ev.kind == caliper_builder::EventKind::select);
    CHECK(ev.fields.at("entities").size() == 1);
    REQUIRE(blueprint_scene_event("select", "world", "model", "{}", {}, &ev));
    CHECK(ev.fields == json{{"entities", json::array()}, {"truncated", false}});
    CHECK_FALSE(blueprint_scene_event("pick", "world", "model", "not json", {}, &ev));
    CHECK_FALSE(blueprint_scene_event("pick", "world", "model", "[1, 2]", {}, &ev));
}

TEST_CASE("scene panel: a pick and a selection give the entity of a program its path in the blueprint") {
    const std::map<std::string, std::string> paths = {{"shapes/near-0123456789ab", "shapes/near"}};
    caliper_builder::Event ev;
    REQUIRE(blueprint_scene_event("pick", "world", "model", R"({"entity": "shapes/near-0123456789ab", "index": 2})", paths, &ev));
    CHECK(ev.fields == json{{"entity", "shapes/near"}, {"index", 2}});
    REQUIRE(blueprint_scene_event("select", "world", "model",
        R"({"entities": [{"entity": "mesh"}, {"entity": "shapes/near-0123456789ab"}], "truncated": false})", paths, &ev));
    CHECK(ev.fields.at("entities") == json{{{"entity", "mesh"}}, {{"entity", "shapes/near"}}});
}

TEST_CASE("scene panel: the test seam asks for a pick only in a scene panel of the blueprint") {
    std::ifstream in(std::string(CALIPER_BLUEPRINT_FIXTURES) + "/instruments.blueprint.toml", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    auto parsed = blueprint::parse_toml(ss.str());
    REQUIRE(parsed.ok());
    BlueprintTextures textures;
    BlueprintRuntime runtime(textures);
    CHECK_FALSE(runtime.pick_scene("world", 0.5f, 0.5f));   // no blueprint yet
    runtime.set_blueprint(parsed.blueprint);
    CHECK(runtime.pick_scene("world", 0.5f, 0.5f));
    CHECK_FALSE(runtime.pick_scene("lr", 0.5f, 0.5f));      // a control
    CHECK_FALSE(runtime.pick_scene("nothing", 0.5f, 0.5f));
}

TEST_CASE("scene panel: include and exclude patterns match a path by segments, with * for one and ** for any") {
    using caliper_live_views::scene_path_matches;
    CHECK(scene_path_matches("blocks/3", "blocks/3"));
    CHECK_FALSE(scene_path_matches("blocks/3", "blocks/30"));
    CHECK(scene_path_matches("blocks/*", "blocks/3"));
    CHECK_FALSE(scene_path_matches("blocks/*", "blocks/3/attn"));
    CHECK_FALSE(scene_path_matches("blocks/*", "blocks"));
    CHECK(scene_path_matches("blocks/**", "blocks"));
    CHECK(scene_path_matches("blocks/**", "blocks/3/attn/heads"));
    CHECK(scene_path_matches("**/heads", "blocks/3/attn/heads"));
    CHECK(scene_path_matches("*/3/**", "blocks/3/attn"));
    CHECK(scene_path_matches("**", "anything/at/all"));
    // An empty pattern or path, and a pattern or path past 16 segments, match nothing.
    CHECK_FALSE(scene_path_matches("", "blocks"));
    CHECK_FALSE(scene_path_matches("blocks", ""));
    std::string deep = "a";
    for (int i = 0; i < 16; ++i) deep += "/a";
    CHECK_FALSE(scene_path_matches("**", deep));
    CHECK_FALSE(scene_path_matches(deep, "a"));
}

// ---- The scene view's starting camera and its fit as the scene arrives ---------------------------
// (design/scenes.md, Starting Camera; design/instrument-interface.md, Starting Camera and Saved
// Views). A scene view on the offscreen canvas's device takes the scene's parts as wire messages.

#include "runtime/blueprint_runtime/blueprint_offscreen.h"

#include "core/stores/export_service.h"
#if defined(__APPLE__)
#include "compute/gfx/metal_backend.h"
#include "runtime/live/scene_overlays.h"
#include "runtime/scene/labels.h"
#include "runtime/ui/sternbild_theme.h"
#include <tuple>
#include "gpu/shaders/generated/programs_metal.h"
#endif
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "protocol/net/json.h"
#include "protocol/net/wire.h"
#include "runtime/scene/camera.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"

#include <cmath>
#include <cstdlib>

#if defined(__APPLE__)
namespace {

namespace wire = caliper_net::wire;

struct OwnedView {
    std::unique_ptr<caliper_gfx::Backend> gfx;
    std::unique_ptr<caliper_live_views::SceneView> view;
};

OwnedView make_view(BlueprintOffscreen* c, const char* up) {
    OwnedView v;
    v.gfx = caliper_gfx::make_metal_backend(c->native_device(), c->native_queue());
    REQUIRE(v.gfx);
    v.view = std::make_unique<caliper_live_views::SceneView>(*v.gfx, caliper_gfx::shaders::kMetalPrograms);
    std::string why;
    REQUIRE_MESSAGE(v.view->init(&why), why);
    wire::SceneView info;
    info.space = CALIPER_NET_SPACE_3D;
    info.up = up;
    v.view->describe(info);
    return v;
}

// A cluster of points around a centre, as one points part of the entity at `path`.
bool add_cluster(caliper_live_views::SceneView& v, const std::string& path, float cx, float cy, float cz,
                 std::vector<float>* keep) {
    keep->clear();
    for (int i = 0; i < 64; ++i) {
        const float a = float(i) * 0.7f;
        keep->insert(keep->end(), {cx + 0.4f * std::cos(a), cy + 0.4f * std::sin(a), cz + 0.05f * float(i % 8)});
    }
    wire::SceneUpdate u;
    u.path = path;
    u.part = CALIPER_NET_PART_POINTS;
    u.params = caliper_net::Json::object();
    wire::Section s;
    s.name = "positions";
    s.dtype = CALIPER_NET_DTYPE_F32;
    s.shape = {64, 3};
    s.data = reinterpret_cast<const uint8_t*>(keep->data());
    s.size = keep->size() * sizeof(float);
    u.arrays.push_back(s);
    std::string why;
    const bool ok = v.apply(u, &why);
    if (!ok) MESSAGE(why);
    return ok;
}

// Whether every point of the view's scene projects inside its picture at its camera.
bool all_inside(const caliper_live_views::SceneView& v, const std::vector<std::vector<float>>& parts) {
    const caliper_scene::CameraMatrices cm =
        caliper_scene::camera_matrices(v.effective_camera(), v.tree(), v.width(), v.height());
    if (!cm.ok) return false;
    for (const auto& p : parts)
        for (size_t i = 0; i + 2 < p.size(); i += 3) {
            double h[4];
            caliper_scene::transform_h(cm.proj * cm.view, {p[i], p[i + 1], p[i + 2]}, h);
            if (!(h[3] > 0) || std::fabs(h[0] / h[3]) > 1.0 || std::fabs(h[1] / h[3]) > 1.0) return false;
        }
    return true;
}

void keep_picture(caliper_live_views::SceneView& v, const char* name) {
    const char* dir = std::getenv(caliper_env::kBlueprintTestDump);
    if (!dir || !*dir) return;
    std::vector<uint8_t> rgba;
    std::string why;
    if (v.read_pixels(&rgba, &why))
        caliper_host::export_write_png_atomic(std::string(dir) + "/" + name, rgba.data(), v.width(), v.height());
}

}  // namespace

TEST_CASE("scene view: the same scene label has identical pixels after different text" * doctest::test_suite("gpu")) {
    auto* c = blueprint_test::canvas();
    if (!c) return;
    REQUIRE(c->look().ui);
    // Use the desktop zoom on a 2x display. At x = 16 the first pixel center
    // lies within half a texel of the left edge of the UI face's f.
    const auto desktop = [](ImGuiIO& io) {
        io.DisplaySize = ImVec2(io.DisplaySize.x / 2, io.DisplaySize.y / 2);
        io.DisplayFramebufferScale = ImVec2(2, 2);
        sternbild::DesktopZoom{}.apply(io);
    };
    REQUIRE(c->resize(1280, 800));  // The test canvas at 2x.
    struct Sample {
        int x, y;
        std::vector<ImU32> mask;
        std::vector<std::tuple<float, float, float, float, ImU32>> vertices;
        std::vector<uint8_t> pixels;
    };
    const auto draw = [&](const std::string& before) {
        // Start each history with the same empty glyph cache, even in the full suite.
        c->with_context([] {
            ImFontAtlas* atlas = ImGui::GetIO().Fonts;
            for (ImFont* font : atlas->Fonts) font->ClearOutputData();
            atlas->CompactCache();
        });
        std::string why;
        const float dt = ImGuiIO{}.DeltaTime;
        const auto history = [&](const ImRect&) {
            ImGui::GetWindowDrawList()->AddText(ImVec2(0, 0), c->look().text, before.c_str());
        };
        REQUIRE_MESSAGE(c->render_step(dt, desktop, history, nullptr, &why), why);
        Sample result{};
        const auto label = [&](const ImRect& area) {
            REQUIRE(ImGui::GetFont() == c->look().ui);
            std::vector<caliper_scene::LabelAnchor> labels(1);
            labels.front().text = "f";
            labels.front().pin = 1;  // Pin the start of the label to the sample position.
            labels.front().x = 16;
            labels.front().y = area.GetCenter().y;
            caliper_live_views::SceneOverlayInput in;
            in.draw = ImGui::GetForegroundDrawList();
            in.labels = &labels;
            in.ink = c->look().text;
            caliper_live_views::draw_scene_overlays(in);
            const auto* glyph = ImGui::GetFontBaked()->FindGlyphNoFallback('f');
            REQUIRE(glyph);
            REQUIRE(glyph->Visible);
            auto* tex = ImGui::GetIO().Fonts->TexData;
            REQUIRE(tex->Format == ImTextureFormat_RGBA32);
            result.x = int(glyph->U0 * tex->Width);
            result.y = int(glyph->V0 * tex->Height);
            for (int y = result.y; y < glyph->V1 * tex->Height; ++y)
                for (int x = result.x; x < glyph->U1 * tex->Width; ++x)
                    result.mask.push_back(*static_cast<const ImU32*>(tex->GetPixelsAt(x, y)));
            // Compare the submitted quad in screen and glyph coordinates.
            for (const auto& v : in.draw->VtxBuffer)
                result.vertices.emplace_back(v.pos.x, v.pos.y, v.uv.x * tex->Width - result.x,
                                             v.uv.y * tex->Height - result.y, v.col);
            REQUIRE(result.vertices.size() == 4);  // One visible glyph.
            REQUIRE(in.draw->VtxBuffer.front().uv.x == glyph->U0);
            REQUIRE(in.draw->VtxBuffer.front().uv.y == glyph->V0);
        };
        REQUIRE_MESSAGE(c->render_step(dt, desktop, label, &result.pixels, &why), why);
        std::vector<uint8_t> blank;
        REQUIRE_MESSAGE(c->render_step(dt, desktop, [](const ImRect&) {}, &blank, &why), why);
        REQUIRE(result.pixels != blank);
        MESSAGE("f at (", result.x, ", ", result.y, ")");
        return result;
    };
    // The alphabet omits f. With the bundled UI face, the extra digits move
    // the next glyph from the interior to the left edge of the atlas.
    const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdeghijklmnopqrstuvwxyz";
    const auto inside = draw(alphabet);
    const auto edge = draw(alphabet + "012");
    REQUIRE(inside.x > 0);
    REQUIRE(edge.x == 0);
    REQUIRE(inside.mask == edge.mask);
    REQUIRE(inside.vertices == edge.vertices);
    CHECK(inside.pixels == edge.pixels);
}

TEST_CASE("scene view: a late viewer fits the parts as they arrive until the person moves the camera") {
    BlueprintOffscreen* c = blueprint_test::canvas();
    if (!c || !c->native_device()) return;
    OwnedView o = make_view(c, "+y");
    caliper_live_views::SceneView& v = *o.view;
    std::vector<float> first, second, third;
    std::string why;
    // The first part arrives: the view fits it.
    REQUIRE(add_cluster(v, "near", 0, 0, 0, &first));
    REQUIRE_MESSAGE(v.render(480, 320, 1.0f, 0xff161616u, &why), why);
    REQUIRE(v.fitted());
    const double d1 = std::get<caliper_scene::Orbit>(v.camera()).distance;
    // The rest arrives later, far away: the view, which nobody moved, frames the whole scene.
    REQUIRE(add_cluster(v, "far", 6, 2, -3, &second));
    REQUIRE(v.render(480, 320, 1.0f, 0xff161616u, &why));
    keep_picture(v, "scene-late-attach-refit.png");
    const double d2 = std::get<caliper_scene::Orbit>(v.camera()).distance;
    CHECK(d2 > 2 * d1);
    CHECK(all_inside(v, {first, second}));
    // Once the person turns the view, new parts no longer move the camera.
    v.orbit(30.0f, 0.0f);
    REQUIRE(v.moved());
    const caliper_scene::Orbit turned = std::get<caliper_scene::Orbit>(v.camera());
    REQUIRE(add_cluster(v, "further", -20, 0, 0, &third));
    REQUIRE(v.render(480, 320, 1.0f, 0xff161616u, &why));
    CHECK(std::get<caliper_scene::Orbit>(v.camera()).distance == turned.distance);
    // A reset frames everything again.
    v.reset();
    REQUIRE(v.render(480, 320, 1.0f, 0xff161616u, &why));
    CHECK(all_inside(v, {first, second, third}));
}

TEST_CASE("scene view: view_camera from the scene's description opens the view and a reset returns to it") {
    BlueprintOffscreen* c = blueprint_test::canvas();
    if (!c || !c->native_device()) return;
    OwnedView o = make_view(c, "+z");
    caliper_live_views::SceneView& v = *o.view;
    wire::SceneView info;
    info.space = CALIPER_NET_SPACE_3D;
    info.up = "+z";
    info.view_camera = caliper_net::Json::object();
    info.view_camera.set("azimuth", -60.0);
    info.view_camera.set("elevation", 35.0);
    v.describe(info);
    std::vector<float> pts;
    REQUIRE(add_cluster(v, "cloud", 1, 1, 0, &pts));
    std::string why;
    REQUIRE(v.render(400, 300, 1.0f, 0xff161616u, &why));
    keep_picture(v, "scene-view-camera.png");
    const auto* orbit = std::get_if<caliper_scene::Orbit>(&v.camera());
    REQUIRE(orbit != nullptr);
    CHECK(orbit->azimuth == -60.0 * caliper_scene::kPi / 180.0);
    CHECK(orbit->elevation == 35.0 * caliper_scene::kPi / 180.0);
    CHECK(orbit->up == caliper_scene::Axis::PosZ);
    CHECK(all_inside(v, {pts}));   // the keys left out come from the fit
    // A target and a distance are used as given, without bounds.
    caliper_scene::StartingCamera s;
    s.form = caliper_scene::StartingCamera::Form::Orbit;
    s.target = caliper_scene::Vec3{1, 1, 0};
    s.distance = 7.5;
    v.set_starting(s);
    REQUIRE(v.render(400, 300, 1.0f, 0xff161616u, &why));
    orbit = std::get_if<caliper_scene::Orbit>(&v.camera());
    REQUIRE(orbit != nullptr);
    CHECK(orbit->distance == 7.5);
    CHECK(orbit->target[0] == 1.0);
    // The person zooms; a new starting camera waits for the reset, which goes to it.
    v.zoom(2.0f, 0.0f, 0.0f, 400.0f, 300.0f);
    REQUIRE(v.moved());
    s.distance = 4.0;
    v.set_starting(s);
    REQUIRE(v.render(400, 300, 1.0f, 0xff161616u, &why));
    CHECK(std::get<caliper_scene::Orbit>(v.camera()).distance != doctest::Approx(4.0));
    v.reset();
    REQUIRE(v.render(400, 300, 1.0f, 0xff161616u, &why));
    CHECK(std::get<caliper_scene::Orbit>(v.camera()).distance == 4.0);
}
TEST_CASE("scene panel: a panel bound to a live scene opens on its view_camera and draws its axes mark") {
    BlueprintOffscreen* c = blueprint_test::canvas();
    if (!c || !c->native_device()) return;
    OwnedView o = make_view(c, "+z");
    caliper_live_views::SceneView& v = *o.view;
    std::vector<float> pts;
    REQUIRE(add_cluster(v, "cloud", 1, 1, 0, &pts));
    caliper_live_views::SceneRectState state;
    const auto draw = [&](const caliper_live_views::SceneRectOptions& opt) {
        return blueprint_test::render(400, 300, [&](const ImRect& area) {
            caliper_live_views::draw_scene_view_in_rect(v, 1.0f, "##options", area.Min, area.GetSize(), opt, state,
                                                        nullptr);
        });
    };
    const auto keep = [](const blueprint_test::Image& img, const char* name) {
        const char* dir = std::getenv(caliper_env::kBlueprintTestDump);
        if (dir && *dir && !img.px.empty())
            caliper_host::export_write_png_atomic(std::string(dir) + "/" + name, img.px.data(), (uint32_t)img.w,
                                                  (uint32_t)img.h);
    };
    // The red of the mark's x arrow in the bottom-right corner (rgba8unorm +/-1 rounding).
    const auto red = [](const blueprint_test::Image& img) {
        return img.count(blueprint_test::near(IM_COL32(222, 92, 84, 255), 1), 280, 180, 400, 300).n;
    };
    // Without the options, as a panel drew before it took them: the scene's own camera, no mark.
    caliper_live_views::SceneRectOptions plain;
    plain.scale_bar = true;
    const blueprint_test::Image before = draw(plain);
    keep(before, "scene-panel-options-without.png");
    CHECK(state.camera_applied.empty());

    blueprint::Panel panel;
    panel.options.scene.view_camera = json{{"azimuth", -60.0}, {"elevation", 35.0}};
    caliper_live_views::SceneRectOptions opt = plain;
    opt.view_camera = blueprint_starting_camera(panel);
    opt.view_camera_key = panel.options.scene.view_camera.dump();
    opt.axes = true;
    const blueprint_test::Image after = draw(opt);
    keep(after, "scene-panel-options.png");
    CHECK(state.camera_applied == opt.view_camera_key);
    const auto* orbit = std::get_if<caliper_scene::Orbit>(&v.camera());
    REQUIRE(orbit != nullptr);
    CHECK(orbit->azimuth == -60.0 * caliper_scene::kPi / 180.0);
    CHECK(orbit->elevation == 35.0 * caliper_scene::kPi / 180.0);
    CHECK(all_inside(v, {pts}));
    CHECK(red(before) == 0);
    CHECK(red(after) > 0);
}
TEST_CASE("scene panel: a live scene panel's include and exclude leave entities out of the view, and the app's window keeps them") {
    BlueprintOffscreen* c = blueprint_test::canvas();
    if (!c || !c->native_device()) return;
    OwnedView o = make_view(c, "+z");
    caliper_live_views::SceneView& v = *o.view;
    std::vector<float> a, b, d;
    REQUIRE(add_cluster(v, "keep/one", 0, 0, 0, &a));
    REQUIRE(add_cluster(v, "drop/two", 2, 0, 0, &b));
    REQUIRE(add_cluster(v, "drop/two/kept", 4, 0, 0, &d));
    const auto shown = [&](const char* path) { return v.tree().drawable(v.tree().find(path)); };
    std::string why;
    caliper_live_views::SceneRectState state;
    caliper_live_views::SceneRectOptions opt;
    opt.include = {"keep/**", "drop/two/kept"};
    opt.exclude = {"keep/one/none"};
    const blueprint_test::Image img = blueprint_test::render(400, 300, [&](const ImRect& area) {
        caliper_live_views::draw_scene_view_in_rect(v, 1.0f, "##filter", area.Min, area.GetSize(), opt, state, nullptr);
    });
    REQUIRE(img.w == 400);
    CHECK(shown("keep/one"));
    CHECK(shown("drop/two/kept"));
    CHECK(shown("drop/two"));   // the ancestor of a kept entity stays, else it would hide it
    opt.include = {"keep/**"};
    blueprint_test::render(400, 300, [&](const ImRect& area) {
        caliper_live_views::draw_scene_view_in_rect(v, 1.0f, "##filter", area.Min, area.GetSize(), opt, state, nullptr);
    });
    CHECK(shown("keep/one"));
    CHECK_FALSE(shown("drop/two"));
    CHECK_FALSE(shown("drop/two/kept"));
    opt.exclude = {"keep/*"};
    blueprint_test::render(400, 300, [&](const ImRect& area) {
        caliper_live_views::draw_scene_view_in_rect(v, 1.0f, "##filter", area.Min, area.GetSize(), opt, state, nullptr);
    });
    CHECK_FALSE(shown("keep/one"));
    // Without a filter, as the app's own window draws the view, every entity shows again.
    v.set_entity_filter("", nullptr);
    REQUIRE(v.render(400, 300, 1.0f, 0xff161616u, &why));
    CHECK(shown("keep/one"));
    CHECK(shown("drop/two"));
    CHECK(shown("drop/two/kept"));
}

TEST_CASE("scene panel: a live scene panel draws the entity of its own program and gives it the path of the blueprint") {
    BlueprintOffscreen* c = blueprint_test::canvas();
    if (!c || !c->native_device()) return;
    OwnedView o = make_view(c, "+z");
    caliper_live_views::SceneView& v = *o.view;
    std::vector<float> a, b, d;
    REQUIRE(add_cluster(v, "shapes/near", 0, 0, 0, &a));                 // of another instrument
    REQUIRE(add_cluster(v, "shapes/near-0123456789ab", 2, 0, 0, &b));    // of this instrument
    REQUIRE(add_cluster(v, "mesh", 4, 0, 0, &d));                        // of the script
    const auto shown = [&](const char* path) { return v.tree().drawable(v.tree().find(path)); };
    caliper_live_views::SceneRectState state;
    caliper_live_views::SceneRectOptions opt;
    const auto draw = [&] {
        blueprint_test::render(400, 300, [&](const ImRect& area) {
            caliper_live_views::draw_scene_view_in_rect(v, 1.0f, "##programs", area.Min, area.GetSize(), opt, state, nullptr);
        });
    };
    opt.program_paths = {{"shapes/near", ""}, {"shapes/near-0123456789ab", "shapes/near"}};
    draw();
    CHECK_FALSE(shown("shapes/near"));
    CHECK(shown("shapes/near-0123456789ab"));
    CHECK(shown("mesh"));
    // The include and the exclude name the paths of the blueprint.
    opt.include = {"shapes/near"};
    draw();
    CHECK_FALSE(shown("shapes/near"));
    CHECK(shown("shapes/near-0123456789ab"));
    CHECK_FALSE(shown("mesh"));
    opt.include.clear();
    opt.exclude = {"shapes/near"};
    draw();
    CHECK_FALSE(shown("shapes/near-0123456789ab"));
    CHECK(shown("mesh"));
    // A page without another instrument draws each entity as the script names it.
    opt.exclude.clear();
    opt.program_paths.clear();
    draw();
    CHECK(shown("shapes/near"));
    CHECK(shown("shapes/near-0123456789ab"));
}
#endif  // __APPLE__
