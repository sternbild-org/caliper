// The blueprint runtime tests of scene entities: offscreen captures and picks
// (design/instrument-interface.md, Scene Entities, Pick Fields and Data Box).
//
// A scene panel draws a surface with a hole, a loss line on the back wall of its data box and
// points, from resolved arrays given by hand, into the scene view that the panel owns on the
// offscreen canvas's device. The tests check what the entities build, that the wide flat box
// fills the panel's width, that a pick at the pixel of a known cell gives its row and column,
// and that the starting camera of view_camera and of a saved view applies.
// Two cases check the item map and the text table of a program with no panel.
// CALIPER_BLUEPRINT_TEST_DUMP=<folder> keeps each picture.
#include "runtime/blueprint_runtime/blueprint_entities.h"
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/live/live_scene.h"
#include "runtime/scene/camera.h"
#include "runtime/scene/pick.h"
#include "compute/gfx/recording_backend.h"

#include "runtime/blueprint_runtime/tests/arcs_test_panel.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/entity_test_scene.h"
#include "../../../../tests/support/gfx/example_draw.h"

#include <core/session/event.h>
#include <core/session/values.h>

#include <doctest/doctest.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace blueprint_test;
using caliper_builder::EntityData;
using caliper_host::EntityScene;
using caliper_host::BlueprintOffscreen;
using caliper_host::BlueprintLayoutPanel;
using caliper_host::BlueprintRuntime;

namespace {

// Pixels of colour, not grey: the colormapped surface, line and points.
bool colourful(uint32_t p) {
    const int r = p & 0xff, g = (p >> 8) & 0xff, b = (p >> 16) & 0xff;
    return std::abs(r - g) > 24 || std::abs(g - b) > 24 || std::abs(r - b) > 24;
}

template <typename T>
caliper_draw::ResourceVersion version_of(const char* id, const std::vector<T>& v, std::int64_t step) {
    caliper_draw::ResourceVersion r;
    r.resource = id;
    r.step = step;
    r.count = std::uint32_t(v.size());
    r.bytes = reinterpret_cast<const std::uint8_t*>(v.data());
    r.size = v.size() * sizeof(T);
    return r;
}

// One frame of a runtime on the recording backend, which updates the versions it shows.
struct RecordingHost {
    caliper_gfx::RecordingBackend gfx;
    caliper_draw::HostTarget target;
    RecordingHost() {
        caliper_gfx::TextureDesc c;
        c.width = 64;
        c.height = 48;
        c.format = caliper_gfx::Format::RGBA8Unorm;
        c.usage = caliper_gfx::kRenderTarget | caliper_gfx::kSampled;
        target.color = gfx.create_texture(c);
        c.format = caliper_gfx::Format::RG32Uint;
        c.usage = caliper_gfx::kRenderTarget;
        target.id = gfx.create_texture(c);
        c.format = caliper_gfx::Format::Depth32Float;
        target.depth = gfx.create_texture(c);
        target.width = 64;
        target.height = 48;
    }
    void frame(caliper_draw::DrawRuntime& rt) {
        std::vector<caliper_gfx::Frame> frames;
        if (rt.encode(&frames, {}, target))
            for (caliper_gfx::Frame& f : frames) gfx.submit(std::move(f));
    }
};

}  // namespace

TEST_CASE("entities: a surface with a hole, a line on the back wall and points build in their data box") {
    const blueprint::Blueprint s = parse(kBlueprint);
    const EntityScene scene = caliper_host::build_entity_scene(s.panels[0], world_data());
    REQUIRE(scene.draws.size() == 3);
    const caliper_host::EntityDraw& t = scene.draws[0];
    CHECK(t.path == "blueprint/terrain");
    CHECK_FALSE(t.error);
    CHECK(t.rows == kRows);
    CHECK(t.cols == kCols);
    // Two triangles a cell, without the 12 x 5 vertices of the hole and the cells that touch them.
    int holes = 0;
    for (int r = 0; r + 1 < kRows; ++r)
        for (int c = 0; c + 1 < kCols; ++c)
            holes += !std::isfinite(height_at(r, c)) || !std::isfinite(height_at(r + 1, c)) ||
                     !std::isfinite(height_at(r, c + 1)) || !std::isfinite(height_at(r + 1, c + 1));
    CHECK(t.indices.size() == size_t(((kRows - 1) * (kCols - 1) - holes) * 6));
    // The box: 2,032 steps by 15 tokens by about 2 norm units is a strip; auto keeps every side
    // at least a quarter of the longest, which is 2 scene units.
    CHECK(scene.box.half[0] == doctest::Approx(1.0));
    CHECK(scene.box.half[1] == doctest::Approx(0.25));
    CHECK(scene.box.half[2] == doctest::Approx(0.25));
    CHECK(scene.box.lo[0] == doctest::Approx(0.0));
    CHECK(scene.box.hi[0] == doctest::Approx(2032.0));
    // The loss line stands on the back wall (y = max) and spans the box's height by its own range.
    const caliper_host::EntityDraw& l = scene.draws[1];
    CHECK_FALSE(l.error);
    CHECK(l.strip);
    CHECK(l.depth_offset == 1);
    float zlo = 9, zhi = -9;
    for (size_t i = 0; i < l.positions.size(); i += 3) {
        CHECK(l.positions[i + 1] == doctest::Approx(0.25));
        zlo = std::min(zlo, l.positions[i + 2]);
        zhi = std::max(zhi, l.positions[i + 2]);
    }
    CHECK(zlo == doctest::Approx(-0.25));
    CHECK(zhi == doctest::Approx(0.25));
    CHECK(scene.draws[2].colormap == 1);   // magma
    CHECK(scene.draws[2].size_px == 6.0f);
    // Picks give the documented fields in data units.
    const auto pf = caliper_host::entity_pick_fields(scene, "blueprint/terrain", 20 * kCols + 3);
    REQUIRE(pf);
    CHECK(pf->entity == "terrain");
    CHECK(pf->row == 20);
    CHECK(pf->column == 3);
    CHECK(pf->step == 320);
    REQUIRE(pf->position);
    CHECK((*pf->position)[0] == doctest::Approx(320.0));
    CHECK((*pf->position)[2] == doctest::Approx(height_at(20, 3)).epsilon(1e-6));
    REQUIRE(pf->value);
    const auto lp = caliper_host::entity_pick_fields(scene, "blueprint/loss", 7);
    REQUIRE(lp);
    CHECK(lp->index == 7);
    CHECK((*lp->position)[0] == doctest::Approx(112.0));
    CHECK((*lp->position)[2] == doctest::Approx(2.0 * std::exp(-7 / 40.0) + 0.2).epsilon(1e-6));
    CHECK_FALSE(caliper_host::entity_pick_fields(scene, "blueprint/none", 0));
}

TEST_CASE("entities: a wrong shape or a length that differs shows nothing for that entity") {
    const blueprint::Blueprint s = parse(kBlueprint);
    PanelData d = world_data();
    d.entities[0].slots[0] = f32("height", "act", {kRows * kCols}, std::vector<float>(kRows * kCols, 1.0f));
    d.entities[1].slots[1] = column("z", "loss.value", std::vector<double>(5, 1.0));
    const EntityScene scene = caliper_host::build_entity_scene(s.panels[0], d);
    CHECK(scene.draws[0].error.code == "entity.shape");
    CHECK(scene.draws[1].error.code == "entity.length");
    CHECK_FALSE(scene.draws[2].error);
}

TEST_CASE("entities: the scene panel opens with its wide box framed, and a pick at a cell gives its row and column" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    Source source;
    Events events;
    const blueprint::Blueprint s = parse(kBlueprint);
    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_scene_layer(canvas_layer(c));
    rt->set_source(&source);
    rt->set_instruments(&events, nullptr);
    rt->set_blueprint(s);
    const int W = 1200, H = 520;
    Image img = render(W, H, [&](const ImRect& area) { rt->draw(area, c->look()); }, 4);
    dump(img, "entities-terrain-framed.png");
    REQUIRE(rt->layout().panels.size() == 1);
    const BlueprintLayoutPanel& lp = rt->layout().panels[0];
    caliper_live_views::SceneView* view = rt->entity_view("world");
    REQUIRE(view != nullptr);
    CHECK(view->notes().empty());
    CHECK(view->counts().entities == 4);   // three entities and the walls of the box
    CHECK(view->box_fit());
    CHECK(view->fitted());
    // The picture covers most of the panel's width: the box is framed, not a strip in its middle.
    // The box and its walls (anything brighter than the ground) span most of the width, and the
    // coloured entities most of that.
    const auto n = img.count(colourful, int(lp.rect.x), int(lp.rect.y), int(lp.rect.right()), int(lp.rect.bottom()));
    REQUIRE(n.n > 2000);
    const int top = int(lp.rect.y) + 30;   // below the panel's title strip
    const uint32_t ground = img.rgb(int(lp.rect.x) + 4, int(lp.rect.bottom()) - 4);
    auto lit = [&](uint32_t p) {
        for (int k = 0; k < 24; k += 8)
            if (std::abs(int((p >> k) & 0xff) - int((ground >> k) & 0xff)) > 20) return true;
        return false;
    };
    int bx0 = W, bx1 = 0, cx0 = W, cx1 = 0, by0 = H, by1 = 0;
    for (int y = top; y < int(lp.rect.bottom()); ++y)
        for (int x = int(lp.rect.x); x < int(lp.rect.right()); ++x) {
            const uint32_t p = img.rgb(x, y);
            if (lit(p)) bx0 = std::min(bx0, x), bx1 = std::max(bx1, x), by0 = std::min(by0, y), by1 = std::max(by1, y);
            if (colourful(p)) cx0 = std::min(cx0, x), cx1 = std::max(cx1, x);
        }
    CHECK(double(bx1 - bx0) > 0.65 * lp.rect.w);
    CHECK(double(by1 - by0) > 0.75 * (lp.rect.bottom() - top));
    CHECK(double(cx1 - cx0) > 0.6 * lp.rect.w);

    // The pixel of cell (row 110, column 1), on the front edge that faces the camera, at the
    // view's camera: a pick there gives that cell.
    const EntityScene& scene = caliper_host::blueprint_scene_content(*rt->entity_scene("world"));
    const caliper_host::EntityDraw& t = scene.draws[0];
    const size_t vi = size_t(110 * kCols + 1);
    const caliper_scene::CameraMatrices cm =
        caliper_scene::camera_matrices(view->effective_camera(), view->tree(), view->width(), view->height());
    REQUIRE(cm.ok);
    double h[4];
    caliper_scene::transform_h(cm.proj * cm.view,
                               {t.positions[vi * 3], t.positions[vi * 3 + 1], t.positions[vi * 3 + 2]}, h);
    const double u = (h[0] / h[3] + 1) * 0.5, v = (1 - h[1] / h[3]) * 0.5;
    REQUIRE(rt->pick_scene("world", float(u), float(v)));
    while (events.got.empty())
        render(W, H, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
    REQUIRE_FALSE(events.got.empty());
    const nlohmann::json& f = events.got.back().fields;
    CAPTURE(f.dump());
    REQUIRE(f.contains("fields"));
    CHECK(f["fields"]["entity"] == "terrain");
    CHECK(std::abs(f["fields"]["row"].get<int>() - 110) <= 1);
    CHECK(std::abs(f["fields"]["column"].get<int>() - 1) <= 1);
    CHECK(f["fields"]["step"].get<int>() == 16 * f["fields"]["row"].get<int>());
    CHECK(f["fields"].contains("x"));
    CHECK(f["fields"].contains("value"));
    c->with_context([&] { rt.reset(); });
}

TEST_CASE("entities: view_camera and a saved view set the starting camera, and a reset returns to it" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    Source source;
    std::string text = kBlueprint;
    const std::string opts = R"(options = { up = "+z" })";
    text.replace(text.find(opts), opts.size(),
                 R"(options = { up = "+z", view_camera = "side", views = [{ name = "side", target = [0.0, 0.0, 0.0], distance = 3.2, azimuth = -70.0, elevation = 28.0 }] })");
    const blueprint::Blueprint s = parse(text);
    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_scene_layer(canvas_layer(c));
    rt->set_source(&source);
    rt->set_blueprint(s);
    const Image img = render(900, 520, [&](const ImRect& area) { rt->draw(area, c->look()); }, 4);
    dump(img, "entities-saved-view.png");
    caliper_live_views::SceneView* view = rt->entity_view("world");
    REQUIRE(view != nullptr);
    const auto* o = std::get_if<caliper_scene::Orbit>(&view->camera());
    REQUIRE(o != nullptr);
    CHECK(o->distance == doctest::Approx(3.2));
    CHECK(o->azimuth == doctest::Approx(-70.0 * caliper_scene::kPi / 180.0));
    CHECK(o->elevation == doctest::Approx(28.0 * caliper_scene::kPi / 180.0));
    CHECK(o->up == caliper_scene::Axis::PosZ);
    // The person turns the view; a reset returns to the saved view.
    view->orbit(40.0f, 10.0f);
    CHECK(view->moved());
    view->reset();
    render(900, 520, [&](const ImRect& area) { rt->draw(area, c->look()); }, 2);
    o = std::get_if<caliper_scene::Orbit>(&view->camera());
    REQUIRE(o != nullptr);
    CHECK(o->azimuth == doctest::Approx(-70.0 * caliper_scene::kPi / 180.0));
    CHECK(o->distance == doctest::Approx(3.2));
    c->with_context([&] { rt.reset(); });
}

TEST_CASE("entities: a line that lies on the surface wins by its depth offset, and loses when pushed back" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    // The ridge of column 8, drawn on the surface itself: x, y and z from the terrain's own data.
    auto ridge_scene = [](int offset) {
        std::string text = kBlueprint;
        const std::string loss = "[[panel.entity]]\npath = \"loss\"";
        text = text.substr(0, text.find(loss));
        text += "[[panel.entity]]\npath = \"ridge\"\ndraw = \"lines\"\nbind = { x = \"loss.step\", y = \"loss.token\", z = "
                "\"loss.value\" }\noptions = { mode = \"strip\", width_px = 3.0, depth_offset = " +
                std::to_string(offset) + " }\n";
        const blueprint::Blueprint s = parse(text);
        PanelData d = world_data();
        std::vector<double> step, token, z;
        for (int r = 0; r < kRows; ++r)
            if (std::isfinite(height_at(r, 8))) {
                step.push_back(r * 16.0);
                token.push_back(8.0);
                z.push_back(height_at(r, 8));
            }
        EntityData ridge;
        ridge.path = "ridge";
        ridge.generation = 1;
        ridge.slots = {column("x", "loss.step", step), column("y", "loss.token", token), column("z", "loss.value", z)};
        d.entities = {d.entities[0], ridge};
        return caliper_host::build_entity_scene(s.panels[0], d);
    };
    auto light = [](uint32_t p) {
        const int r = p & 0xff, g = (p >> 8) & 0xff, b = (p >> 16) & 0xff;
        return r > 190 && g > 190 && b > 190;
    };
    size_t seen[2] = {0, 0};
    const int offsets[2] = {1, -8};
    for (int k = 0; k < 2; ++k) {
        caliper_host::EntityScene scene = ridge_scene(offsets[k]);
        scene.walls = false;
        REQUIRE_FALSE(scene.draws[1].error);
        CHECK(scene.draws[1].depth_offset == offsets[k]);
        std::unique_ptr<caliper_gfx::Backend> gfx;
        caliper_gfx::Backend* backend = nullptr;
        const caliper_gfx::ProgramDesc* programs = nullptr;
        std::string why;
        REQUIRE_MESSAGE(canvas_layer(c)(&gfx, &backend, &programs, &why), why);
        caliper_live_views::SceneView view(*backend, programs);
        REQUIRE_MESSAGE(view.init(&why), why);
        view.set_box_fit(true);
        std::vector<std::string> drawn_paths;
        caliper_host::apply_entity_scene(view, scene, &drawn_paths);
        REQUIRE_MESSAGE(view.render(900, 420, 1.0f, 0xff161616u, &why), why);
        Image img;
        img.w = 900;
        img.h = 420;
        REQUIRE_MESSAGE(view.read_pixels(&img.px, &why), why);
        seen[k] = img.count(light).n;
        if (k == 0) dump(img, "entities-ridge-depth-offset.png");
    }
    MESSAGE("ridge pixels with offset 1: " << seen[0] << ", with offset -8: " << seen[1]);
    CHECK(seen[0] > 400);
    CHECK(seen[0] > 3 * seen[1]);
}

// The entities drawn by the library pieces against the generic draw through the scene view's switch
// (live_scene.h): the surface with its hole and its window's steps by surface@1 over its
// grid, the strip of the loss by path@1, the points by points@1 and the walls of the box by lines@1.
// The pictures agree under the rules of the pieces' match tests (an interior pixel of the pieces'
// IDs within 1 level, as surface@1's match allows, every other pixel within 1 level of a generic
// pixel of its 3 x 3 neighbourhood), and a pick at an interior pixel gives the same entity, item and
// pick fields in both views.
TEST_CASE("entities: the library pieces draw the surface, the path, the points and the walls as generic scene pieces do" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    const blueprint::Blueprint s = parse(kBlueprint);
    const EntityScene scene = caliper_host::build_entity_scene(s.panels[0], world_data());
    const int W = 640, H = 400;
    struct Drawn {
        std::unique_ptr<caliper_gfx::Backend> gfx;
        caliper_gfx::Backend* backend = nullptr;
        std::unique_ptr<caliper_live_views::SceneView> view;
        Image img;
        std::vector<uint64_t> ids;
    };
    auto draw = [&](bool specialized, Drawn* d) {
        const caliper_gfx::ProgramDesc* programs = nullptr;
        std::string why;
        REQUIRE_MESSAGE(canvas_layer(c)(&d->gfx, &d->backend, &programs, &why), why);
        d->view = std::make_unique<caliper_live_views::SceneView>(*d->backend, programs);
        REQUIRE_MESSAGE(d->view->init(&why), why);
        d->view->set_box_fit(true);
        std::vector<std::string> drawn_paths;
        const std::vector<std::string> paths = {"loss"};
        caliper_host::apply_entity_scene(*d->view, scene, &drawn_paths, &paths);
        if (!specialized) {
            for (auto index : d->view->tree().path_order()) {
                const auto entity = d->view->tree().entity_at(index);
                const auto path = d->view->tree().path(entity);
                for (int part = 1; part <= caliper_scene::kPrimitiveCount; ++part)
                    d->view->set_piece_batch(path, caliper_scene::Primitive(part), nullptr);
            }
        }
        REQUIRE_MESSAGE(d->view->render(W, H, 1.0f, 0xff161616u, &why), why);
        d->img.w = W;
        d->img.h = H;
        REQUIRE_MESSAGE(d->view->read_pixels(&d->img.px, &why), why);
        d->ids.assign(size_t(W) * H, 0);
        if (d->view->id_target()) {
            const caliper_gfx::Readback rb = d->backend->read_texture(d->view->id_target(), 0, 0, W, H);
            std::vector<uint8_t> bytes;
            REQUIRE(rb);
            REQUIRE(d->backend->wait(d->backend->last_use(d->view->id_target())));
            REQUIRE(d->backend->take_readback(rb, &bytes));
            for (size_t i = 0; i < d->ids.size() && i * 8 + 8 <= bytes.size(); ++i) {
                uint32_t pair[2];
                std::memcpy(pair, bytes.data() + i * 8, 8);
                d->ids[i] = pair[0] == 0 ? 0 : (uint64_t(pair[0]) << 32 | pair[1]) + 1;
            }
        }
    };
    Drawn pieces, generic;
    draw(true, &pieces);
    draw(false, &generic);
    const caliper_live_views::SceneShapeCounts counts = pieces.view->shape_counts();
    CHECK(counts.pieces == 4);
    dump(pieces.img, "entities-pieces.png");
    dump(generic.img, "entities-generic.png");

    auto px = [&](const Image& img, int x, int y) {
        uint32_t v;
        std::memcpy(&v, img.px.data() + (size_t(y) * W + x) * 4, 4);
        return v;
    };
    auto gap = [](uint32_t a, uint32_t b) {
        int g = 0;
        for (int k = 0; k < 4; ++k) g = std::max(g, std::abs(int((a >> (8 * k)) & 0xffu) - int((b >> (8 * k)) & 0xffu)));
        return g;
    };
    auto interior = [&](int x, int y, int r) {
        const uint64_t own = pieces.ids[size_t(y) * W + x];
        if (own == 0) return false;
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx)
                if (pieces.ids[size_t(std::clamp(y + dy, 0, H - 1)) * W + std::clamp(x + dx, 0, W - 1)] != own) return false;
        return true;
    };
    size_t differ = 0, failed = 0, inside = 0;
    int max_in = 0, max_edge = 0;
    std::string first;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const uint32_t p = px(pieces.img, x, y), b = px(generic.img, x, y);
            if (p != b) ++differ;
            int g = gap(p, b);
            const bool in = interior(x, y, 1);
            if (in) {
                ++inside;
                max_in = std::max(max_in, g);
            } else {
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        g = std::min(g, gap(p, px(generic.img, std::clamp(x + dx, 0, W - 1), std::clamp(y + dy, 0, H - 1))));
                max_edge = std::max(max_edge, g);
            }
            if (g > 1 && failed++ == 0)
                first = "pixel (" + std::to_string(x) + ", " + std::to_string(y) + ") " + (in ? "interior" : "edge") +
                        " gap " + std::to_string(g);
        }
    MESSAGE("entities on pieces: " << differ << " of " << W * H << " pixels differ, " << inside
                                   << " interior pixels with a largest gap of " << max_in << ", largest edge gap "
                                   << max_edge << ", " << failed << " outside the rules");
    CHECK_MESSAGE(failed == 0, first);
    CHECK(inside > 4000);   // the surface's IDs change from vertex to vertex

    // Picks at interior pixels on a grid: the same hit, and the same pick fields of the entity.
    const EntityScene& sc = scene;
    size_t asked = 0, agreed = 0;
    std::string first_pick;
    auto take = [](caliper_gfx::Backend& g, caliper_live_views::SceneView& v, caliper_scene::Hit* hit) {
        REQUIRE(caliper_test_pieces::wait_for_pick_readbacks(g, v.id_target(), v.depth_target()));
        const auto r = v.poll_pick(hit);
        REQUIRE(r != caliper_scene::PickResult::Pending);
        return r;
    };
    for (int y = 3; y < H; y += 5)
        for (int x = 3; x < W; x += 5) {
            if (!interior(x, y, 1)) continue;
            std::string why;
            caliper_scene::Hit hp, hb;
            REQUIRE(pieces.view->request_pick(x + 0.5f, y + 0.5f, &why));
            const auto rp = take(*pieces.backend, *pieces.view, &hp);
            REQUIRE(generic.view->request_pick(x + 0.5f, y + 0.5f, &why));
            const auto rb = take(*generic.backend, *generic.view, &hb);
            ++asked;
            bool same = rp == caliper_scene::PickResult::Hit && rb == rp;
            if (same) {
                const std::string path = pieces.view->tree().path(hp.entity);
                same = path == generic.view->tree().path(hb.entity) && hp.item == hb.item && hp.primitive == hb.primitive;
                const auto fp = caliper_host::entity_pick_fields(sc, path, hp.item);
                const auto fb = caliper_host::entity_pick_fields(sc, path, hb.item);
                same = same && fp.has_value() == fb.has_value();
            }
            if (same) ++agreed;
            else if (first_pick.empty())
                first_pick = "at (" + std::to_string(x) + ", " + std::to_string(y) + "): pieces " +
                             (rp == caliper_scene::PickResult::Hit
                                  ? pieces.view->tree().path(hp.entity) + " " + std::to_string(hp.item)
                                  : "result " + std::to_string(int(rp))) +
                             ", generic " +
                             (rb == caliper_scene::PickResult::Hit
                                  ? generic.view->tree().path(hb.entity) + " " + std::to_string(hb.item)
                                  : std::string("no hit"));
        }
    MESSAGE("entities on pieces: picks " << agreed << " of " << asked << " agree");
    CHECK(asked > 20);
    CHECK_MESSAGE(agreed == asked, first_pick);
    pieces.view.reset();
    generic.view.reset();
}

TEST_CASE("entities: view_camera angles open the panel at those angles with its box framed" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    Source source;
    std::string text = kBlueprint;
    const std::string opts = R"(options = { up = "+z" })";
    text.replace(text.find(opts), opts.size(), R"(options = { up = "+z", view_camera = { azimuth = -62.0, elevation = 32.0 } })");
    const blueprint::Blueprint s = parse(text);
    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_scene_layer(canvas_layer(c));
    rt->set_source(&source);
    rt->set_blueprint(s);
    const Image img = render(1000, 520, [&](const ImRect& area) { rt->draw(area, c->look()); }, 4);
    dump(img, "entities-view-camera.png");
    caliper_live_views::SceneView* view = rt->entity_view("world");
    REQUIRE(view != nullptr);
    const auto* o = std::get_if<caliper_scene::Orbit>(&view->camera());
    REQUIRE(o != nullptr);
    CHECK(o->azimuth == doctest::Approx(-62.0 * caliper_scene::kPi / 180.0));
    CHECK(o->elevation == doctest::Approx(32.0 * caliper_scene::kPi / 180.0));
    // The distance and the target come from the box fit: the box fills the picture.
    const caliper_scene::CameraMatrices cm =
        caliper_scene::camera_matrices(view->effective_camera(), view->tree(), view->width(), view->height());
    REQUIRE(cm.ok);
    const caliper_host::EntityBox& box = caliper_host::blueprint_scene_content(*rt->entity_scene("world")).box;
    double x0 = 9, x1 = -9, y0 = 9, y1 = -9;
    for (int k = 0; k < 8; ++k) {
        double h[4];
        caliper_scene::transform_h(cm.proj * cm.view,
                                   {(k & 1) ? box.half[0] : -box.half[0], (k & 2) ? box.half[1] : -box.half[1],
                                    (k & 4) ? box.half[2] : -box.half[2]},
                                   h);
        x0 = std::min(x0, h[0] / h[3]), x1 = std::max(x1, h[0] / h[3]);
        y0 = std::min(y0, h[1] / h[3]), y1 = std::max(y1, h[1] / h[3]);
    }
    CHECK(std::max(x1 - x0, y1 - y0) > 1.8);   // one side spans the picture, within its margin
    CHECK(x1 <= 1.0);
    CHECK(x0 >= -1.0);
    CHECK(y1 <= 1.0);
    CHECK(y0 >= -1.0);
    c->with_context([&] { rt.reset(); });
}

TEST_CASE("programs: the item map gives an item's fields and index, and refuses an item past the count or the bytes") {
    RecordingHost h;
    caliper_draw::DrawRuntime rt(h.gfx, true);
    caliper_draw::Instance inst;
    inst.program = "tower_arcs";
    inst.panel = "world";
    const caliper_draw::Verdict v = rt.install(hashed_arcs(), inst, 1u << 24);
    REQUIRE_MESSAGE(v.ok(), std::string(v.code + ": " + v.message));
    const ex::ArcResources res = ex::arc_resources();
    REQUIRE(res.arcs.size() > 2);
    REQUIRE(rt.set_resource(version_of("heads", res.heads, 0)).ok());
    REQUIRE(rt.set_resource(version_of("arcs", res.arcs, 0)).ok());
    REQUIRE(rt.set_resource(version_of("labels", res.labels, 0)).ok());
    CHECK_FALSE(rt.pick(0));   // no frame showed a version yet
    h.frame(rt);
    const std::optional<caliper_draw::PickedItem> p = rt.pick(1);
    REQUIRE(p);
    CHECK(p->program == "tower_arcs");
    CHECK(p->item == 1);
    CHECK(p->step == 0);
    std::map<std::string, double> f(p->fields.begin(), p->fields.end());
    const ex::Arc& a = res.arcs[1];
    CHECK(f.at("layer") == a.layer);
    CHECK(f.at("head") == a.head);
    CHECK(f.at("from_token") == a.from_token);
    CHECK(f.at("to_token") == a.to_token);
    CHECK(f.at("weight") == doctest::Approx(a.weight));
    CHECK(f.at("score") == doctest::Approx(a.score));
    // The first four integer fields of the map, in its order: layer, head and the token pair.
    CHECK(p->index == std::array<std::int32_t, 4>{std::int32_t(a.layer), std::int32_t(a.head),
                                                  std::int32_t(a.from_token), std::int32_t(a.to_token)});
    // An item that a fragment wrote past the valid count, or past what the copy holds.
    CHECK_FALSE(rt.pick(std::uint32_t(res.arcs.size())));
    CHECK_FALSE(rt.pick(0xffffffffu));
    // A version whose count says one element more than its bytes hold is refused, and the copy
    // keeps the version shown; a version of two elements then holds no third.
    std::vector<ex::Arc> fewer(res.arcs.begin(), res.arcs.begin() + 2);
    caliper_draw::ResourceVersion shortv = version_of("arcs", fewer, 1);
    shortv.count = 3;
    CHECK_FALSE(rt.set_resource(shortv).ok());
    h.frame(rt);
    REQUIRE(rt.pick(2));
    CHECK(rt.pick(2)->step == 0);
    REQUIRE(rt.set_resource(version_of("arcs", fewer, 1)).ok());
    h.frame(rt);
    REQUIRE(rt.pick(1));
    CHECK(rt.pick(1)->step == 1);
    CHECK_FALSE(rt.pick(2));
}

TEST_CASE("programs: the text table gives a label at each valid anchor and refuses a string past the table and an anchor that is not finite") {
    RecordingHost h;
    caliper_draw::DrawRuntime rt(h.gfx, true);
    caliper_draw::Instance inst;
    inst.program = "tower_arcs";
    inst.panel = "world";
    const blueprint::Piece piece = hashed_arcs();
    REQUIRE(rt.install(piece, inst, 1u << 24).ok());
    const ex::ArcResources res = ex::arc_resources();
    REQUIRE(rt.set_resource(version_of("heads", res.heads, 0)).ok());
    REQUIRE(rt.set_resource(version_of("arcs", res.arcs, 0)).ok());
    REQUIRE(rt.set_resource(version_of("labels", res.labels, 0)).ok());
    h.frame(rt);
    const std::vector<caliper_draw::Label> all = rt.labels();
    REQUIRE(all.size() == res.labels.size());
    CHECK(all[3].text == piece.draw->text->strings[res.labels[3].string]);
    CHECK(all[3].position[0] == res.labels[3].position[0]);
    std::vector<ex::Label> bad = res.labels;
    bad[0].string = 999;                                   // past the table's strings
    bad[1].position[1] = std::numeric_limits<float>::quiet_NaN();
    bad[2].position[2] = std::numeric_limits<float>::infinity();
    REQUIRE(rt.set_resource(version_of("labels", bad, 1)).ok());
    h.frame(rt);
    const std::vector<caliper_draw::Label> kept = rt.labels();
    CHECK(kept.size() == res.labels.size() - 3);
    for (const caliper_draw::Label& l : kept) CHECK(l.text != "");
}
