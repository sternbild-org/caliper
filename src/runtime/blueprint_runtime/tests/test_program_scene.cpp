// Programs of pieces in a scene panel (design/programmable-graphics.md, Picking and Text): the pick of an item, the versions
// that a frame shows, and the camera of each frame.
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/scene/camera.h"
#include "protocol/net/wire.h"

#include "runtime/blueprint_runtime/tests/arcs_test_panel.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/entity_test_scene.h"
#include "../../../../tests/support/gfx/example_draw.h"

#include <caliper/embed.h>
#include <caliper/live.h>
#include <core/session/events.h>
#include <core/session/history.h>
#include <core/session/values.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <cfloat>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace blueprint_test;
using caliper_host::BlueprintLayoutPanel;
using caliper_host::BlueprintOffscreen;
using caliper_host::BlueprintRuntime;

namespace {

// A core with an offscreen canvas and the live scene `model`, as an attachment opens them; a
// close destroys the scene's view and its backend, as a detach does.
struct LiveCore {
    CaliperCore* core = nullptr;
    bool open() {
        CaliperCoreDesc cd{};
        cd.struct_size = sizeof cd;
        cd.renderer = CALIPER_RENDERER_DEFAULT;
        core = caliper_core_create(&cd);
        if (!core) return false;
        CaliperCanvasDesc cv{};
        cv.struct_size = sizeof cv;
        cv.mode = CALIPER_CANVAS_OFFSCREEN;
        cv.width = 64;
        cv.height = 64;
        cv.content_scale = 1.0f;
        if (caliper_core_attach_canvas(core, nullptr, &cv) != 1) return false;
        std::string why;
        const bool ok = caliper_live_views::scene_open(
            core, "model", caliper_net::wire::SceneView{CALIPER_NET_SPACE_3D, "+y", ""}, &why);
        if (!ok) MESSAGE(why);
        return ok && caliper_live_views::scene_view(core, "model") != nullptr;
    }
    void close() {
        if (core) caliper_core_shutdown(core);
        core = nullptr;
    }
    ~LiveCore() { close(); }
};

double field_of(const nlohmann::json& f, const char* name) {
    return f.contains("fields") && f["fields"].contains(name) ? f["fields"][name].get<double>() : -1.0;
}

// A drag moves the camera of a scene panel at each frame, and each frame draws the panel's scene and
// its program with the camera of that frame: with no new version, as while the run is paused, and
// with versions that arrive every few frames, as a slow run sends them. The test compares the camera, the clip matrix
// and the scene pixels across frames.
struct DragFrame {
    std::uint64_t scene = 0, programs = 0;
    std::string camera, drawn;
    caliper_scene::Mat4 program_clip;   // the clip-from-world matrix of the programs' frame
    std::vector<std::uint8_t> pixels;   // the panel's picture, on every 15th frame
};

constexpr int kReadBackEvery = 15;   // drag() reads the picture back after every 15th frame

// A left drag across the panel from 25 % to 75 % of its width, one move a frame, and what each frame
// drew. `before` runs before each frame of the drag with its index, from 1. The frames of the drag
// read nothing back, as the app's frames do not.
std::vector<DragFrame> drag(ArcsPanel& p, caliper_live_views::SceneView& view, int moves,
                            const std::function<void(int)>& before = nullptr) {
    float r[4];
    REQUIRE(p.rt->scene_rect("world", r));
    auto input = [&](const std::function<void(ImGuiIO&)>& fn) { p.c->with_context([&] { fn(ImGui::GetIO()); }); };
    auto frame = [&] {
        std::string why;
        REQUIRE_MESSAGE(p.c->render(1, [&](const ImRect& area) { p.rt->draw(area, p.c->look()); }, nullptr, &why),
                        why);
    };
    const float y = r[1] + 0.5f * r[3];
    auto x_at = [&](int k) { return r[0] + (0.25f + 0.5f * float(k) / float(moves)) * r[2]; };
    input([&](ImGuiIO& io) { io.AddMousePosEvent(x_at(0), y); });
    frame();
    input([&](ImGuiIO& io) { io.AddMouseButtonEvent(0, true); });
    frame();
    std::vector<DragFrame> out;
    for (int k = 1; k <= moves; ++k) {
        if (before) before(k);
        input([&](ImGuiIO& io) { io.AddMousePosEvent(x_at(k), y); });
        frame();
        DragFrame f;
        f.scene = view.cost().frames;
        f.programs = view.program_frames();
        f.camera = camera_now(view);
        f.drawn = view.drawn_camera_text();
        f.program_clip = view.program_clip();
        if (k % kReadBackEvery == 0) {
            std::string why;
            REQUIRE_MESSAGE(view.read_pixels(&f.pixels, &why), why);
        }
        out.push_back(f);
    }
    input([&](ImGuiIO& io) { io.AddMouseButtonEvent(0, false); });
    frame();
    input([&](ImGuiIO& io) { io.AddMousePosEvent(-FLT_MAX, -FLT_MAX); });
    frame();
    return out;
}

// Each frame of the drag drew the scene and the program once, with the camera of that frame, which
// the drag moved: the scene's camera and the programs' clip matrix change at every frame.
void check_each_frame(const std::vector<DragFrame>& frames, int moves) {
    REQUIRE(frames.size() == (std::size_t)moves);   // drag() keeps one frame per move
    for (std::size_t i = 1; i < frames.size(); ++i) {
        CAPTURE(i);
        CHECK(frames[i].scene == frames[i - 1].scene + 1);
        CHECK(frames[i].programs == frames[i - 1].programs + 1);
        CHECK(frames[i].drawn == frames[i].camera);
        CHECK(frames[i].camera != frames[i - 1].camera);
        CHECK(std::memcmp(frames[i].program_clip.m, frames[i - 1].program_clip.m, sizeof frames[i].program_clip.m) != 0);
    }
    // The pictures that the GPU drew follow the camera: each one read back differs from the one before.
    const std::vector<std::uint8_t>* last = nullptr;
    int compared = 0;
    for (const DragFrame& f : frames) {
        if (f.pixels.empty()) continue;
        if (last) {
            CHECK(f.pixels.size() == last->size());
            CHECK(f.pixels != *last);
            ++compared;
        }
        last = &f.pixels;
    }
    // drag() reads back every kReadBackEvery-th frame, and each read back but the first is compared.
    CHECK(compared == moves / kReadBackEvery - 1);
}

}  // namespace

TEST_CASE("programs: a piece in a scene panel is picked at its pixel, gives its item map's fields, writes a select state and places its labels" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    Source source;
    Events events;
    std::string text = kBlueprint;
    const std::string opts = "options = { up = \"+z\" }";
    text.replace(text.find(opts), opts.size(),
                 "options = { up = \"+z\", select = { state = \"picked_head\", field = \"head\" } }");
    text += "[[state]]\nid = \"picked_head\"\ntype = \"integer\"\nmin = 0\nmax = 63\n";
    blueprint::Blueprint s = parse(text.c_str());
    const blueprint::Piece piece = hashed_arcs();
    s.pieces.push_back(piece);
    blueprint::Program prog;
    prog.id = "tower_arcs";
    blueprint::PieceRef pin;
    pin.name = piece.name;
    pin.version = piece.version;
    pin.hash = piece.hash;
    pin.from = blueprint::PieceFrom::inline_piece;
    prog.piece = pin;
    prog.panel = "world";
    prog.bind = {{"attn0", "live:blocks.0.attn.weights"}, {"attn1", "live:blocks.1.attn.weights"}};
    s.programs.push_back(prog);
    caliper_builder::StepHistory history;
    history.configure(s);   // the pins of the blueprint's programs, whose resources it keeps
    caliper_builder::ValueStore values;
    values.reset(s);
    const ex::ArcResources res = ex::arc_resources();
    keep_version(history, "heads", res.heads, 0);
    keep_version(history, "arcs", res.arcs, 0);
    keep_version(history, "labels", res.labels, 0);
    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_scene_layer(canvas_layer(c));
    rt->set_source(&source);
    rt->set_instruments(&events, nullptr);
    rt->set_instrument_state(&values, &history);
    rt->set_blueprint(s);
    const int W = 1200, H = 520;
    Image img;
    caliper_live_views::SceneView* view = nullptr;
    for (;;) {
        img = render(W, H, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
        view = rt->entity_view("world");
        if (!view || view->draw_runtimes().empty()) continue;
        const auto* runtime = view->draw_runtimes()[0];
        REQUIRE_MESSAGE(runtime->status().error.ok(), runtime->status().error.message);
        if (!runtime->labels().empty()) break;
    }
    dump(img, "programs-arcs-labels.png");
    REQUIRE(view != nullptr);
    REQUIRE(view->draw_runtimes().size() == 1);
    const caliper_draw::DrawRuntime* arcs = view->draw_runtimes()[0];
    CAPTURE(arcs->status().error.code);
    CAPTURE(arcs->status().error.message);
    REQUIRE(arcs->status().state == caliper_draw::DrawState::running);
    CHECK(arcs->labels().size() == res.labels.size());

    float u = 0, v = 0;
    std::uint32_t expected = 0;
    REQUIRE(arc_pixel(*view, &u, &v, &expected));
    events.got.clear();
    REQUIRE(rt->pick_scene("world", u, v));
    const auto pick_event = [&]() -> const caliper_builder::Event* {
        for (const caliper_builder::Event& e : events.got)
            if (e.kind == caliper_builder::EventKind::pick) return &e;
        return nullptr;
    };
    while (!pick_event())
        render(W, H, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
    REQUIRE(pick_event() != nullptr);
    const nlohmann::json& f = pick_event()->fields;
    CAPTURE(f.dump());
    CHECK(f["program"] == "tower_arcs");
    const std::uint32_t item = f["item"].get<std::uint32_t>();
    CHECK(item == expected);
    REQUIRE(item < res.arcs.size());
    const ex::Arc& a = res.arcs[item];
    CHECK(f["fields"]["layer"] == a.layer);
    CHECK(f["fields"]["head"] == a.head);
    CHECK(f["fields"]["from_token"] == a.from_token);
    CHECK(f["fields"]["to_token"] == a.to_token);
    CHECK(f["index"] == nlohmann::json::array({a.layer, a.head, a.from_token, a.to_token}));
    // What selection.get returns for the panel, and the state that the panel's select wrote.
    const std::optional<caliper_builder::PickFields> last = values.last_pick("world");
    REQUIRE(last);
    const nlohmann::json got = caliper_builder::pick_fields_json(*last);
    CHECK(got["program"] == "tower_arcs");
    CHECK(got["head"] == a.head);
    CHECK(got["fields"]["to_token"] == a.to_token);
    blueprint::Reference state;
    state.kind = blueprint::Reference::Kind::state;
    state.target = "picked_head";
    CHECK(values.value(state) == a.head);
    c->with_context([&] { rt.reset(); });
}

// A panel's pick state outlives the views that it drew: a detach destroys a live scene's view and
// its backend, a new attachment makes another, and a patch that drops the scene binding draws the
// panel's own scene on another backend. Each pick reads the view that the panel draws now, with
// the version that its frame showed.

TEST_CASE("programs: a pick after a detach, a new attachment or a patch that drops the scene binding reads the view the panel draws now" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    auto first = std::make_unique<LiveCore>();
    REQUIRE(first->open());
    CaliperCore* attached = first->core;
    // The panel's own scene makes one texture first on its backend, so that its handles are not
    // those of the live scene's backend: a handle of one backend that reached another would read
    // another texture there.
    // Only a borrowed backend survives the panel. Return its texture when the test ends.
    struct BorrowedTexture {
        caliper_gfx::Backend* backend = nullptr;
        caliper_gfx::Texture texture;
        ~BorrowedTexture() {
            if (backend) backend->release(texture);
        }
    } extra;
    BlueprintRuntime::SceneLayer layer = [open = canvas_layer(c), &extra](
        std::unique_ptr<caliper_gfx::Backend>* owned, caliper_gfx::Backend** gfx,
        const caliper_gfx::ProgramDesc** programs, std::string* why) {
        if (!open(owned, gfx, programs, why)) return false;
        caliper_gfx::TextureDesc d;
        d.width = d.height = 4;
        d.format = caliper_gfx::Format::RGBA8Unorm;
        d.usage = caliper_gfx::kSampled;
        extra.texture = (*gfx)->create_texture(d);
        REQUIRE(extra.texture);
        if (!*owned) extra.backend = *gfx;
        return true;
    };
    ArcsPanel p(c, arcs_blueprint(true), layer);
    p.rt->set_live_core([&] { return attached; });
    caliper_live_views::SceneView* live = p.running();
    REQUIRE(live != nullptr);
    CHECK(p.pick(*live)["program"] == "tower_arcs");

    // The run detaches and the app attaches to another, while the panel is not drawn: the view
    // and the backend of the first pick are gone.
    first.reset();
    attached = nullptr;
    auto second = std::make_unique<LiveCore>();
    REQUIRE(second->open());
    attached = second->core;
    live = p.running();
    REQUIRE(live != nullptr);
    CHECK(p.pick(*live)["program"] == "tower_arcs");

    // panel.patch drops the scene binding: the panel draws its own scene, on another backend.
    p.rt->set_blueprint(arcs_blueprint(false));
    caliper_live_views::SceneView* own = p.running();
    REQUIRE(own != nullptr);
    CHECK(&own->backend() != &live->backend());
    CHECK(p.pick(*own)["program"] == "tower_arcs");

    // The run detaches while the panel draws its own scene: the live scene's backend goes.
    second.reset();
    attached = nullptr;
    CHECK(p.pick(*own)["program"] == "tower_arcs");

    // A different instrument can use the same panel ID. Before its first draw it has no texture.
    REQUIRE(own->has_target());
    p.rt->clear_blueprint();
    auto next = arcs_blueprint(false);
    next.instrument.title = "Next";
    p.rt->set_blueprint(next);
    p.rt->update();
    auto* fresh = p.rt->scene_view_of("world");
    REQUIRE(fresh != nullptr);
    CHECK_FALSE(fresh->has_target());
}

TEST_CASE("programs: a page draws the entities of its own programs in a live scene, and a pick gives the path of the blueprint" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    LiveCore live;
    if (!live.open()) {
        MESSAGE("skipped: no offscreen canvas or scene view for the embed core");
        return;
    }
    caliper_live_views::SceneView* view = caliper_live_views::scene_view(live.core, "model");
    std::vector<float> square;
    for (int i = 0; i < 1600; ++i) square.insert(square.end(), {float(i % 40) * 0.05f, float(i / 40) * 0.05f, 0.0f});
    for (const char* path : {"shapes/near", "shapes/near-0123456789ab"}) {
        caliper_net::wire::SceneUpdate u;
        u.path = path;
        u.part = CALIPER_NET_PART_POINTS;
        u.params = caliper_net::Json::object();
        caliper_net::wire::Section positions;
        positions.name = "positions";
        positions.dtype = CALIPER_NET_DTYPE_F32;
        positions.shape = {1600, 3};
        positions.data = reinterpret_cast<const std::uint8_t*>(square.data());
        positions.size = square.size() * sizeof(float);
        u.arrays.push_back(positions);
        std::string why;
        REQUIRE_MESSAGE(view->apply(u, &why), why);
    }
    auto page = std::make_shared<caliper_builder::PageBlueprint>();
    page->resolved = parse("caliper_blueprint = 4\n[[panel]]\nid = \"world\"\nprimitive = \"scene\"\n"
                           "bind = { scene = \"live:model\" }\noptions = { include = [\"shapes/near\"] }\n");
    auto frame = std::make_shared<caliper_builder::PageFrame>();
    const PanelData data{{}, {}, "world", blueprint::Primitive::scene};
    frame->shown.push_back(std::make_shared<const caliper_builder::ShownPanel>(
        caliper_builder::ShownPanel::settled(std::make_shared<const PanelData>(data), {})));
    // The other window shows an instrument whose program draws under this path.
    frame->program_entities["model"] = {{"shapes/near", ""}, {"shapes/near-0123456789ab", "shapes/near"}};

    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_live_core([&] { return live.core; });
    rt->set_blueprint(page->resolved);
    rt->set_frame_snapshot(page, frame);
    const auto draw = [&] { render(600, 400, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1); };
    draw();
    CHECK_FALSE(view->tree().drawable(view->tree().find("shapes/near")));
    REQUIRE(view->tree().drawable(view->tree().find("shapes/near-0123456789ab")));

    // The pick reads the picture. A shape shows only after the device has compiled its program.
    const auto points = [&] { return view->shape_runtimes().at(0)->status().state; };
    REQUIRE(view->shape_runtimes().size() == 1);
    while (points() == caliper_draw::DrawState::waiting || points() == caliper_draw::DrawState::compiled) draw();
    REQUIRE(points() == caliper_draw::DrawState::running);
    draw();
    REQUIRE(rt->pick_scene("world", 0.5f, 0.5f));
    // The next draw drops a command that the host did not take, thus the case takes after each draw.
    std::vector<caliper_builder::CommandInvocation> sent;
    while (sent.empty()) {
        draw();
        sent = rt->take_control_commands();
    }
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].name == "selection.input");
    CHECK(sent[0].args.at("fields").at("entity") == "shapes/near");
    c->with_context([&] { rt.reset(); });
}

TEST_CASE("programs: a pick gives the fields of the version its frame showed, and a version at the same step replaces it" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* own = p.running();
    REQUIRE(own != nullptr);
    // A newer version arrives after the frame that the pick reads and before the readback answers.
    std::vector<ex::Arc> newer = p.res.arcs;
    for (ex::Arc& a : newer) a.weight += 100.0f;
    nlohmann::json f = p.pick(*own, 1, [&] { p.publish_step(newer, 1); });
    REQUIRE(f.is_object());
    CAPTURE(f.dump());
    REQUIRE(f["item"].get<std::uint32_t>() < p.res.arcs.size());
    CHECK(f["step"] == 0);
    CHECK(field_of(f, "weight") == doctest::Approx(p.res.arcs[f["item"].get<std::uint32_t>()].weight));
    // The next pick reads the newer version, which the frames now show.
    p.draw(2);
    f = p.pick(*own);
    REQUIRE(f.is_object());
    CHECK(f["step"] == 1);
    CHECK(field_of(f, "weight") == doctest::Approx(newer[f["item"].get<std::uint32_t>()].weight));
    // A version that replaces the one shown at the same step, as a fork from that step sends.
    std::vector<ex::Arc> same = p.res.arcs;
    for (ex::Arc& a : same) a.weight += 200.0f;
    keep_version(p.history, "arcs", same, 1);
    p.draw(2);
    f = p.pick(*own);
    REQUIRE(f.is_object());
    CHECK(f["step"] == 1);
    CHECK(field_of(f, "weight") == doctest::Approx(same[f["item"].get<std::uint32_t>()].weight));
}

TEST_CASE("programs: a runtime that goes takes its history back from the program host of the process" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    const blueprint::Blueprint s = arcs_blueprint(false);
    auto first = std::make_unique<ArcsPanel>(c, s, canvas_layer(c));
    REQUIRE(first->running() != nullptr);
    // The history stays, its runtime goes; a runtime that gave no history then draws nothing of it.
    caliper_builder::StepHistory kept;
    kept.configure(s);
    const ex::ArcResources res = ex::arc_resources();
    keep_version(kept, "heads", res.heads, 0);
    keep_version(kept, "arcs", res.arcs, 0);
    keep_version(kept, "labels", res.labels, 0);
    first->rt->set_instrument_state(&first->values, &kept);
    first.reset();
    NoData source;
    Events events;
    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_scene_layer(canvas_layer(c));
    rt->set_source(&source);
    rt->set_instruments(&events, nullptr);
    rt->set_blueprint(s);
    for (int k = 0; k < 4; ++k) render(1200, 520, [&](const ImRect& area) { rt->draw(area, c->look()); }, 2);
    caliper_live_views::SceneView* view = rt->scene_view_of("world");
    REQUIRE(view != nullptr);
    CHECK(view->draw_runtimes().empty());
    c->with_context([&] { rt.reset(); });
}

TEST_CASE("programs: a runtime that goes takes its history back also after another runtime gave the event sink" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    const blueprint::Blueprint s = arcs_blueprint(false);
    // The history and the values outlive the runtime that gave them, thus a host that still read
    // them would draw the arcs.
    caliper_builder::StepHistory kept;
    kept.configure(s);
    caliper_builder::ValueStore values;
    values.reset(s);
    const ex::ArcResources res = ex::arc_resources();
    keep_version(kept, "heads", res.heads, 0);
    keep_version(kept, "arcs", res.arcs, 0);
    keep_version(kept, "labels", res.labels, 0);
    auto first = std::make_unique<ArcsPanel>(c, s, canvas_layer(c));
    REQUIRE(first->running() != nullptr);
    first->rt->set_instrument_state(&values, &kept);
    // A second runtime gives the host its event sink, and no values or history.
    NoData source;
    Events events;
    std::unique_ptr<BlueprintRuntime> rt;
    c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
    rt->set_scene_layer(canvas_layer(c));
    rt->set_source(&source);
    rt->set_instruments(&events, nullptr);
    first.reset();   // the first runtime goes: its history and values leave the host, the sink stays
    rt->set_blueprint(s);
    for (int k = 0; k < 4; ++k) render(1200, 520, [&](const ImRect& area) { rt->draw(area, c->look()); }, 2);
    caliper_live_views::SceneView* view = rt->scene_view_of("world");
    REQUIRE(view != nullptr);
    CHECK(view->draw_runtimes().empty());
    c->with_context([&] { rt.reset(); });
}

TEST_CASE("programs: a drag in a panel of programs draws each frame with that frame's camera, with no new version" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    const std::vector<DragFrame> frames = drag(p, *view, 90);
    check_each_frame(frames, 90);
    CHECK(view->draw_runtimes()[0]->resource_step("arcs") == 0);
}

TEST_CASE("programs: a drag in a panel of programs draws each frame with that frame's camera while versions arrive slowly" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    caliper_live_views::SceneView* view = p.running();
    REQUIRE(view != nullptr);
    // A version every 20 frames: a third of a second apart at 60 Hz.
    std::vector<ex::Arc> arcs = p.res.arcs;
    std::int64_t step = 0;
    const std::vector<DragFrame> frames = drag(p, *view, 90, [&](int k) {
        if (k % 20 != 0) return;
        for (ex::Arc& a : arcs) a.weight *= 0.99f;
        p.publish_step(arcs, ++step);
    });
    check_each_frame(frames, 90);
    CHECK(step == 4);
    CHECK(view->draw_runtimes()[0]->resource_step("arcs") == step);
}

TEST_CASE("programs: source gate lets resources advance at their own cadence and holds pixels while pending" *
          doctest::test_suite("gpu")) {
    BlueprintOffscreen* c = canvas();
    if (!c) return;
    ArcsPanel p(c, arcs_blueprint(false), canvas_layer(c));
    auto* view = p.running();
    REQUIRE(view != nullptr);
    auto arcs = p.res.arcs;
    for (auto& arc : arcs) arc.weight *= 0.5f;
    // Advancing arcs while heads and labels stay at step 0 updates arcs at its own cadence.
    keep_version(p.history, "arcs", arcs, 1);
    p.draw(2);
    CHECK(view->draw_runtimes()[0]->resource_step("arcs") == 1);
    CHECK(view->draw_runtimes()[0]->resource_step("heads") == 0);
    CHECK(view->draw_runtimes()[0]->resource_step("labels") == 0);

    // Removing a declared resource's publication makes it pending and holds the previous pixels.
    std::vector<std::uint8_t> before, held;
    std::string why;
    REQUIRE_MESSAGE(view->read_pixels(&before, &why), why);
    p.history.clear();
    keep_version(p.history, "heads", p.res.heads, 2);
    keep_version(p.history, "arcs", arcs, 2);
    p.draw(2);
    REQUIRE_MESSAGE(view->read_pixels(&held, &why), why);
    CHECK(held == before);
    CHECK(view->draw_runtimes()[0]->resource_step("arcs") == 1);

    // Publishing the pending resource lets the scene advance to step 2.
    keep_version(p.history, "labels", p.res.labels, 2);
    p.draw(2);
    CHECK(view->draw_runtimes()[0]->resource_step("arcs") == 2);
    CHECK(view->draw_runtimes()[0]->resource_step("labels") == 2);
}
