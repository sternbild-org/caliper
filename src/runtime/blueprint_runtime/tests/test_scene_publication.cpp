// The frame owns scene adoption, the test owns the event that releases the compiler.
#include "core/commands/queue.h"
#include "runtime/draw/draw_host.h"
#include "runtime/draw/draw_runtime_impl.h"
#include "core/commands/command_table.h"
#include "core/session/program_commands.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/draw/library_pieces.h"
#include "runtime/draw/scene_compiler.h"
#include "runtime/draw/scene_pieces.h"
#include "runtime/interface_engine/ui_panel_host.h"
#include "runtime/live/live_panel_store.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/live/ui_scene_host.h"

#include "compute/programs/pieces.h"
#include "compute/programs/sandbox.h"
#include "gpu/shaders/generated/programs_webgpu.h"
#include "support/gfx/draw_runtime_fixtures.h"

#include <doctest/doctest.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot3d.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <set>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

namespace {
namespace cd = caliper_draw;
namespace gfx = caliper_gfx;
namespace live = caliper_live_views;
namespace ex = caliper_test_pieces;

struct Feed final : cd::DrawFeed {
    std::vector<cd::PanelProgram> writers;
    std::vector<float> values = ex::field_pattern();
    std::map<std::string, cd::DrawStatus> states;
    std::string stop;
    bool supply = true;
    std::int64_t step = 1;
    std::uint64_t rev = 0;

    Feed() { add("field"); }
    void add(const char* name) {
        auto& writer = writers.emplace_back();
        writer.piece = ex::attention_field();
        writer.instance.program = name;
        writer.instance.panel = "plot";
        writer.pick_id = (1u << 24) + std::uint32_t(writers.size());
        revise();
    }
    void revise(std::string extra = {}) {
        auto& writer = writers.back();
        writer.piece.files["draw.wgsl"] += "\n// revision " + std::to_string(++rev) + "\n" + extra;
        writer.revision = rev;
    }
    std::uint64_t revision() const override { return rev; }
    std::vector<cd::PanelProgram> programs() const override { return writers; }
    std::shared_ptr<cd::DrawFeed> snapshot() const override { return std::make_shared<Feed>(*this); }
    void frame(cd::DrawRuntime& rt, cd::FrameInputs* in) override {
        if (rt.instance().program == stop) rt.frame_refused("fixture frame refusal");
        if (!supply) return;
        in->cursor_step = in->latest_step = step;
        in->params = ex::pack({1, 2, double(step)}, writers.front().piece);
        rt.set_resource(caliper_test_draw_runtime::version("pattern", values, step));
    }
    void status(const cd::DrawRuntime& rt) override { states[rt.instance().program] = rt.status(); }
};

void drain(gfx::Backend& backend);

struct Publication {
    std::mutex mutex;
    std::condition_variable event;
    const std::thread::id owner = std::this_thread::get_id();
    unsigned starts = 0, results = 0, hold = 1;
    bool wrong_thread = false;
    bool refuse_shape = false;
    std::set<std::string> shapes;
    // A live slot keeps the layout after the worker releases its private result.
    std::weak_ptr<const gfx::ProgramInfo> layout;
    bool built = false;
    Feed feed;
    gfx::RecordingBackend backend;
    live::SceneView view{backend, nullptr};

    explicit Publication(unsigned blocked = 1, bool warm = true) : hold(0) {
        auto factory = cd::scene_compile_factory(backend);
        factory.translate = [this, translate = factory.translate](const auto& source, const auto& build) {
            std::unique_lock lock(mutex);
            wrong_thread |= std::this_thread::get_id() == owner;
            ++starts;
            event.notify_all();
            event.wait(lock, [&] { return wrong_thread || starts != hold; });
            if (refuse_shape) return cd::Verdict{caliper_builder::programs::kProgramLayerRefused,
                                                  "Shape compile failed.", {}};
            lock.unlock();
            return translate(source, build);
        };
        factory.program = [this, create = factory.program](const auto& desc, auto& why) {
            auto program = create(desc, why);
            if (desc.label) {
                const std::string label = desc.label;
                shapes.insert(label.substr(0, label.find(' ')));
            }
            layout = program.layout;
            built = bool(program.object);
            return program;
        };
        backend.scenes->interactive = true;
        backend.scenes->compiler = std::make_shared<cd::SceneCompiler>(std::move(factory), [this] {
            std::lock_guard lock(mutex);
            // The viewport can request a generated key mask before the draw pass.
            if (results < starts) ++results;
            event.notify_all();
        });
        if (warm) {
            // Isolate the blueprint events from the device's initial shape requests.
            live::SceneView initial(backend, gfx::shaders::kWebgpuPrograms);
            REQUIRE(initial.render(64, 64, 1, 0, nullptr));
            drain(backend);
            backend.clear_log();
            std::lock_guard lock(mutex);
            starts = results = 0;
            built = false;
            layout.reset();
        }
        hold = blocked;
        view.set_draw_feed(&feed);
    }
    ~Publication() {
        release();
        backend.scenes->compiler.reset();
    }
    void release() {
        std::lock_guard lock(mutex);
        hold = 0;
        event.notify_all();
    }
    void started() {
        std::unique_lock lock(mutex);
        event.wait(lock, [&] { return starts >= hold || results >= hold; });
        REQUIRE_FALSE(wrong_thread);
        REQUIRE(starts == hold);
        REQUIRE(results < hold);
    }
    void complete(unsigned count = 1) {
        std::unique_lock lock(mutex);
        event.wait(lock, [&] { return results >= count; });
        REQUIRE_FALSE(wrong_thread);
    }
    void draw(unsigned size = 64) {
        std::string why;
        view.poll();
        REQUIRE_MESSAGE(view.render(size, size, 1, 0, &why), why);
    }
};

namespace cs = caliper_builder::blueprint;
namespace fixture = caliper_test_draw_runtime;

struct PanelRevision {
    cs::Blueprint blueprint;
    cs::Piece piece = ex::attention_field();
    fixture::Sink sink;
    cd::DrawHost host;
    Publication p{2};
    int layer = 0;
    bool first_resolves = true;
    std::optional<std::int64_t> step = 1;

    PanelRevision() {
        cs::PieceInput input;
        input.name = "pattern";
        input.kind = cs::InputKind::buffer;
        input.layout = piece.resources.front().layout;
        piece.inputs = {input};
        piece.resources.clear();
        piece.derive.reset();
        piece.files.erase("derive.wgsl");
        auto field = fixture::instance_of("field", "attention_field", "plot");
        field.bind["pattern"] = "program:first/pattern";
        cs::Reference state;
        state.kind = cs::Reference::Kind::state;
        state.target = "layer";
        field.params["layer"] = state;
        field.params["gain"] = 2.0;
        blueprint.programs = {field, fixture::instance_of("first", "attention_field", ""),
                              fixture::instance_of("other", "attention_field", "")};
        host.set_events(&sink);
        host.set_resolver([&](const auto&, const auto& program, cs::Piece* out) {
            if (program.id == "first" && !first_resolves)
                return cd::Verdict{caliper_builder::programs::kPieceMissing, "Source piece missing.", {}};
            *out = program.id == "field" ? piece : ex::attention_field();
            return cd::Verdict{};
        });
        host.set_evaluate([&](const auto& ref) { return nlohmann::json(ref.target == "layer" ? layer : 0); });
        host.set_resources([&](const auto& name, const auto&, auto cursor, auto* out, auto*) {
            if (name == "first" && !step) return false;
            const auto latest = name == "first" ? *step : 9;
            *out = fixture::version("pattern", p.feed.values, cursor < 0 ? latest : std::min(cursor, latest));
            return true;
        });
        p.view.set_draw_feed(host.feed("plot"));
    }

    const cd::DrawRuntime& drawn() const { return *p.view.draw_runtimes().at(0); }

    void first() {
        host.reconcile(blueprint);
        // Nothing holds this compile, thus it can end before its own draw does.
        p.draw();
        p.complete();
        p.draw();
        REQUIRE(p.view.program_step() == step);
        REQUIRE(drawn().internals().params_shown == ex::pack({0, 0, 2}, piece));
    }
    void change() {
        // A change of binding alone can reuse the compiled source.
        piece.files["draw.wgsl"] += "\n// changed source\n";
        host.reconcile(blueprint);
        p.draw();
        REQUIRE(p.view.compiling());
        p.started();
    }
    void publish() {
        p.release();
        p.complete(2);
        p.draw();
        REQUIRE_FALSE(p.view.compiling());
    }
};

TEST_CASE("DrawnParameterLayout") {
    PanelRevision r;
    r.first();
    const auto old = r.piece;
    r.piece.params.insert(r.piece.params.begin(), ex::param("offset", cs::ParamType::f32, 3, 0, 4));
    r.change();
    CHECK(r.drawn().internals().params_shown == ex::pack({0, 0, 2}, old));
    r.publish();
    CHECK(r.drawn().internals().params_shown == ex::pack({3, 0, 0, 2}, r.piece));
}

TEST_CASE("DrawnStateReference") {
    PanelRevision r;
    r.first();
    r.blueprint.programs.front().params["layer"] = 0.0;
    r.change();
    r.layer = 1;
    r.p.draw();
    CHECK(r.drawn().internals().params_shown == ex::pack({1, 0, 2}, r.piece));
    r.publish();
    CHECK(r.drawn().internals().params_shown == ex::pack({0, 0, 2}, r.piece));
}

TEST_CASE("DrawnBufferBinding") {
    PanelRevision r;
    r.first();
    r.blueprint.programs.front().bind["pattern"] = "program:other/pattern";
    SUBCASE("A later step reaches the original binding") {
        r.change();
        CHECK(r.p.view.program_step() == 1);
        r.step = 2;
        r.p.draw();
        CHECK(r.p.view.program_step() == 2);
    }
    SUBCASE("A piece viewport takes a snapshot of the requested revision") {
        r.change();
        auto snapshot = r.host.feed("plot")->snapshot();
        r.p.view.set_draw_feed(snapshot.get());
        r.step = 2;
        r.layer = 1;
        r.p.draw();
        CHECK(r.p.view.program_step() == 2);
        CHECK(r.drawn().internals().params_shown == ex::pack({1, 0, 2}, r.piece));
        r.p.view.set_draw_feed(r.host.feed("plot"));
    }
    SUBCASE("The drawn revision keeps its last version after history drops the removed source") {
        r.blueprint.programs.erase(r.blueprint.programs.begin() + 1);
        r.step.reset();
        r.change();
        r.p.draw();
        CHECK(r.p.view.program_step() == 1);
    }
    r.publish();
    CHECK(r.p.view.program_step() == 9);
}

TEST_CASE("An unresolved source still supplies the steps that history keeps at the cursor") {
    PanelRevision r;
    r.first();
    r.first_resolves = false;
    r.host.reconcile(r.blueprint);
    r.step = 2;
    r.host.set_cursor({2, 2, true, 0});
    auto* feed = r.host.feed("plot");
    REQUIRE(caliper::source_gate(feed->sources()).complete());
    r.p.draw();
    CHECK(r.p.view.program_step() == 2);

    live::SceneView other(r.p.backend, nullptr);
    other.set_draw_feed(feed);
    REQUIRE(other.render(64, 64, 1, 0, nullptr));
    CHECK(other.program_step() == 2);
    r.host.set_cursor({1, 2, false, 1});
    r.p.draw();
    REQUIRE(other.render(64, 64, 1, 0, nullptr));
    CHECK(r.p.view.program_step() == 1);
    CHECK(other.program_step() == 1);
}

TEST_CASE("Each of two consecutive refused revisions emits one refusal") {
    PanelRevision r;
    auto& source = r.piece.files["draw.wgsl"];
    const auto original = source;
    source += "\nfn invalid() { let bad = ; }\n";
    r.host.reconcile(r.blueprint);
    r.p.draw();
    r.p.complete();
    r.p.draw();
    auto& events = r.sink.events;
    REQUIRE(events.size() == 1);
    CHECK(events.front().fields.at("change") == "refused");

    source = original + "\nfn corrected() { let value = unknown_value; }\n";
    r.change();
    CHECK(events.size() == 1);
    r.publish();
    REQUIRE(events.size() == 2);
    CHECK(events.back().fields.at("change") == "refused");
    CHECK(events.back().fields.at("program") == "field");
    r.p.draw();
    CHECK(events.size() == 2);
}

namespace wire = caliper_net::wire;
using gfx::shaders::kWebgpuPrograms;

void shape(live::SceneView& view, const char* path, bool lines = false) {
    const float positions[] = {0, 0, 0, 1, 0, 0};
    wire::SceneUpdate u;
    u.path = path;
    u.part = lines ? CALIPER_NET_PART_LINES : CALIPER_NET_PART_POINTS;
    u.arrays.push_back(wire::Section::make("positions", CALIPER_NET_DTYPE_F32, {lines ? 2 : 1, 3},
                                           positions, (lines ? 6 : 3) * sizeof(float)));
    if (!lines) u.params.set("labels", caliper_net::Json::array()).push(path);
    std::string why;
    REQUIRE_MESSAGE(view.apply(u, &why), why);
}

wire::SceneUpdate pinhole() {
    wire::SceneUpdate camera;
    camera.path = "eye";
    camera.part = CALIPER_NET_PART_CAMERA;
    for (const char* key : {"width", "height", "fx", "fy"}) camera.params.set(key, 64);
    for (const char* key : {"cx", "cy"}) camera.params.set(key, 32);
    return camera;
}

// The single worker publishes this ticket after all earlier requests have a result.
void drain(gfx::Backend& backend) {
    auto fence = cd::scene_compiler(backend)->request("test fence", [](const auto&) { return cd::SceneResult{}; });
    REQUIRE(fence);
    fence->wait();
}

TEST_CASE("ClosedShapePipelines") {
    std::atomic<unsigned> programs{0}, pipelines{0};
    std::atomic<bool> wrong_thread{false};
    const auto frame = std::this_thread::get_id();
    fixture::Host target;
    auto& backend = target.gfx;
    auto factory = cd::scene_compile_factory(backend);
    auto count = [&](auto make, std::atomic<unsigned>& total) {
        return [&, make](const auto& desc, auto&&... args) {
            ++total;
            if (std::this_thread::get_id() == frame) wrong_thread = true;
            return make(desc, args...);
        };
    };
    factory.program = count(factory.program, programs);
    factory.render = count(factory.render, pipelines);
    factory.compute = count(factory.compute, pipelines);
    backend.scenes->compiler = std::make_shared<cd::SceneCompiler>(std::move(factory));
    SUBCASE("Window") { backend.scenes->interactive = true; }
    SUBCASE("Headless shot") { backend.scenes->interactive = false; }
    {
        live::SceneView first(backend, kWebgpuPrograms);
        shape(first, "one");
        REQUIRE(first.render(64, 64, 1, 0, nullptr));
        if (!backend.scenes->interactive) REQUIRE(first.has_target());
        drain(backend);
        REQUIRE(first.render(64, 64, 1, 0, nullptr));
        REQUIRE(first.has_target());
    }
    REQUIRE(programs.load() > 0);
    REQUIRE(pipelines.load() > 0);
    programs = pipelines = 0;
    // A camera overlay changes the matrix. A highlight uses the color-only variant.
    // These targets have one sample and the same formats as the view.
    for (const char* name : {"points", "lines", "arrows", "boxes", "mesh", "image", "depth",
                             "segmentation", "frustum", "surface", "path"}) {
        CAPTURE(name);
        auto* piece = cd::library_piece(name);
        REQUIRE(piece);
        cd::DrawRuntime rt(backend, false);
        cd::Instance instance;
        instance.program = name;
        instance.from = cs::PieceFrom::library;
        const auto verdict = rt.install(*piece, instance, 1);
        REQUIRE_MESSAGE(verdict.ok(), verdict.message);
        drain(backend);
        REQUIRE(rt.poll_install());
        REQUIRE_MESSAGE(rt.status().state == cd::DrawState::compiled, rt.status().error.message);
        for (const auto& slot : rt.internals().slots) {
            cd::ResourceVersion v;
            v.resource = slot.id;
            v.step = 1;
            if (slot.texture) {
                v.width = v.height = 1;
                v.format = slot.format_name;
            }
            v.count = 1;
            std::vector<std::uint8_t> data(slot.texture ? 4 : slot.layout.stride);
            v.size = data.size();
            v.bytes = data.data();
            REQUIRE(rt.set_resource(v).ok());
        }
        for (unsigned variant = 0; variant < 4; ++variant) {
            auto out = target.target;
            if (!(variant & 1)) out.depth = {};
            if (!(variant & 2)) out.id = {};
            std::vector<gfx::Frame> frames;
            REQUIRE_MESSAGE(rt.encode(&frames, {}, out), rt.status().error.message);
            CHECK_FALSE(frames.empty());
        }
    }
    for (auto id : {gfx::shaders::ProgramId::key_mask, gfx::shaders::ProgramId::colormap_texture}) {
        auto ticket = cd::scene_compiler(backend)->generated(kWebgpuPrograms[std::size_t(id)]);
        ticket->wait();
        CHECK(ticket->result()->error.ok());
    }
    {
        live::SceneView next(backend, kWebgpuPrograms);
        shape(next, "two");
        REQUIRE(next.render(64, 64, 1, 0, nullptr));
        drain(backend);
        REQUIRE(next.render(64, 64, 1, 0, nullptr));
        next.select_polygon({0, 0, 64, 0, 64, 64, 0, 64});
        REQUIRE(next.render(64, 64, 1, 0, nullptr));
        CHECK(next.shape_counts().marks > 0);
        CHECK_FALSE(next.compiling());
        const auto camera = pinhole();
        REQUIRE(next.apply(camera, nullptr));
        REQUIRE(next.look_through(camera.path, nullptr));
        wire::SceneUpdate overlay;
        overlay.path = "eye/anchor";
        overlay.part = CALIPER_NET_PART_POINTS;
        const float pixel[] = {32, 32};
        overlay.arrays.push_back(wire::Section::make("positions", CALIPER_NET_DTYPE_F32, {1, 2}, pixel, sizeof(pixel)));
        overlay.params.set("labels", caliper_net::Json::array()).push("overlay");
        REQUIRE(next.apply(overlay, nullptr));
        REQUIRE(next.render(64, 64, 1, 0, nullptr));
        CHECK_FALSE(next.compiling());
        const auto labels = next.labels();
        CHECK(std::any_of(labels.begin(), labels.end(), [](const auto& label) { return label.text == "overlay"; }));
    }
    drain(backend);
    CHECK_FALSE(wrong_thread.load());
    CHECK(programs.load() == 0);
    CHECK(pipelines.load() == 0);
    // Adoption uses separate backend hooks. These calls would create objects on the frame thread.
    CHECK(backend.count(gfx::RecordingBackend::OpKind::Create, gfx::HandleKind::Program) == 0);
    CHECK(backend.count(gfx::RecordingBackend::OpKind::Create, gfx::HandleKind::Pipeline) == 0);
}

TEST_CASE("TreeDuringBlueprintCompile") {
    PanelRevision r;
    r.p.release();
    auto& view = r.p.view;
    shape(view, "moving");
    shape(view, "removed");
    r.host.reconcile(r.blueprint);
    r.p.draw();
    drain(r.p.backend);
    r.p.draw();
    REQUIRE(view.shape_runtimes().size() == 2);
    const auto old_id = view.shape_runtimes().front()->pick_id();
    REQUIRE(view.request_pick(32, 32, nullptr));
    {
        std::lock_guard lock(r.p.mutex);
        r.p.hold = r.p.starts + 1;
    }
    r.blueprint.programs.front().bind["pattern"] = "program:other/pattern";
    r.change();
    for (const char* name : {"moving", "removed"}) {
        wire::SceneClear clear;
        clear.path = name;
        REQUIRE(view.apply(clear, nullptr));
    }
    shape(view, "moving", true);
    shape(view, "added");
    const float moved[] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1};
    wire::SceneTransforms transform;
    transform.paths = {"moving"};
    transform.matrices = wire::Section::make("matrices", CALIPER_NET_DTYPE_F32, {1, 16}, moved, sizeof(moved));
    REQUIRE(view.apply(transform, nullptr));
    view.fit();
    r.step = 2;
    r.p.draw();
    CHECK(view.compiling());
    CHECK(view.program_step() == 2);
    caliper_scene::Hit hit;
    CHECK(view.poll_pick(&hit) == caliper_scene::PickResult::Dropped);
    const auto labels = view.labels();
    REQUIRE(labels.size() == 1);
    CHECK(labels.front().text == "added");
    const auto current = view.shape_runtimes();
    REQUIRE(current.size() == 2);
    const auto cm = caliper_scene::camera_matrices(view.effective_camera(), view.tree(), view.width(), view.height());
    for (const auto* rt : current) {
        const auto& impl = rt->internals();
        const bool lines = impl.piece.name == "lines";
        const std::string path = lines ? "moving" : "added";
        CHECK(rt->instance().program == "scene:" + path + "#" + (lines ? "lines" : "points"));
        CHECK(rt->pick_id() != old_id);
        CHECK(rt->pick(0).has_value());
        const auto model = view.tree().world(view.tree().find(path));
        const auto expected = cm.proj * (cm.view * model);
        const auto bytes = r.p.backend.buffer_bytes(impl.view);
        std::array<float, 16> clip;
        REQUIRE(bytes.size() >= sizeof(clip));
        std::memcpy(clip.data(), bytes.data(), sizeof(clip));
        for (int i = 0; i < 16; ++i) CHECK(clip[i] == float(expected.m[i]));
    }
    CHECK(current.front()->internals().piece.name != current.back()->internals().piece.name);
    r.p.release();
    drain(r.p.backend);
    r.p.draw();
    CHECK_FALSE(view.compiling());
    CHECK(view.program_step() == 9);
}

TEST_CASE("ShapeDeviceReplacement") {
    auto draw_first = [](Publication& p) {
        p.view.set_draw_feed(nullptr);
        shape(p.view, "only", true);
        p.draw();
        REQUIRE(p.view.compiling());
        p.started();
        CHECK_FALSE(p.view.has_target());
        p.release();
        drain(p.backend);
        p.draw();
        CHECK(p.view.has_target());
        CHECK_FALSE(p.view.compiling());
        CHECK(p.shapes.count("frustum") == 1);
        CHECK(p.shapes.count("points") == 1);
    };
    Publication original(1, false);
    draw_first(original);
    original.backend.scenes->compiler->device_lost();
    Publication replacement(1, false);
    draw_first(replacement);
}

TEST_CASE("AtomicFirstDraw") {
    Publication p(2);
    p.feed.add("second");
    p.draw();
    REQUIRE(p.view.compiling());
    p.started();
    p.draw();
    CHECK_FALSE(p.view.has_target());
    std::vector<uint8_t> pixels;
    CHECK_FALSE(p.view.read_pixels(&pixels, nullptr));
    CHECK(p.view.generation() == 0);
    CHECK(p.view.program_frames() == 0);
    p.release();
    p.complete(2);
    p.draw();
    CHECK(p.view.generation() == 1);
    CHECK(p.view.program_frames() == 2);
}

TEST_CASE("StreamingSteps") {
    Publication p;
    p.draw();
    REQUIRE(p.view.compiling());
    p.started();
    p.feed.step = 2;
    p.draw();
    p.release();
    p.complete();
    p.feed.step = 3;
    p.draw();
    CHECK(p.view.program_step() == 3);
    p.feed.step = 4;
    p.draw();
    CHECK(p.view.program_step() == 4);
    CHECK(p.starts == 1);
}

TEST_CASE("LiveResizeAndPick") {
    Publication p(2);
    p.draw();
    p.complete();
    p.draw();
    const auto* previous = p.view.draw_runtimes().at(0);
    const auto generation = p.view.generation();
    p.feed.revise();
    p.feed.step = 2;
    p.draw(128);
    p.started();
    CHECK(p.view.compiling());
    CHECK(p.view.width() == 128);
    CHECK(p.view.draw_runtimes().at(0) == previous);
    CHECK(p.view.program_step() == 2);
    std::vector<uint8_t> pixels;
    REQUIRE(p.view.read_pixels(&pixels, nullptr));
    CHECK(pixels.size() == 128 * 128 * 4);
    CHECK(p.view.request_pick(1, 1, nullptr));
    CHECK(p.view.request_program_pick(1, 1, nullptr) != 0);
    CHECK(p.view.generation() == generation + 1);
    p.release();
    p.complete(2);
    p.draw(128);
    CHECK_FALSE(p.view.compiling());
    CHECK(p.view.program_frames() == 1);
    CHECK(p.view.generation() == generation + 2);
}

// The synchronous recording path uses the same feed and source as the worker.
void compare_result(const Publication& p) {
    Feed feed = p.feed;
    feed.states.clear();
    gfx::RecordingBackend backend;
    live::SceneView reference(backend, nullptr);
    reference.set_draw_feed(&feed);
    REQUIRE(reference.render(64, 64, 1, 0, nullptr));
    CHECK(p.view.notes() == reference.notes());
    REQUIRE(p.feed.states.size() == feed.states.size());
    for (const auto& [name, expected] : feed.states) {
        const auto& actual = p.feed.states.at(name);
        CHECK(actual.state == expected.state);
        CHECK(actual.draws == expected.draws);
        CHECK(actual.resource_step == expected.resource_step);
        CHECK(actual.error.code == expected.error.code);
        CHECK(actual.error.message == expected.error.message);
        CHECK(actual.error.line == expected.error.line);
    }
}

TEST_CASE("MixedRefusal") {
    Publication p(3);
    p.draw();
    p.complete();
    p.draw();
    const auto* previous = p.view.draw_runtimes().at(0);
    const auto camera = p.view.drawn_camera_text();
    p.feed.revise();
    p.feed.add("broken");
    p.feed.revise("fn invalid() { let bad = ; }");
    p.draw();
    p.started();
    p.feed.step = 2;
    p.view.pan(3, 4, 64);
    p.draw();
    REQUIRE(p.view.compiling());
    REQUIRE(p.view.draw_runtimes().size() == 1);
    CHECK(p.view.draw_runtimes().front() == previous);
    CHECK(p.view.drawn_camera_text() != camera);
    CHECK(p.view.program_step() == 2);
    CHECK(p.feed.states.count("broken") == 0);
    p.release();
    p.complete(3);
    p.draw();
    CHECK_FALSE(p.view.waiting_for_frame());
    CHECK(p.view.program_frames() == 1);
    CHECK(p.feed.states.at("field").state == cd::DrawState::running);
    const auto& broken = p.feed.states.at("broken");
    CHECK(broken.state == cd::DrawState::refused);
    CHECK(broken.error.line > 0);
    CHECK(broken.error.message.find("draw.wgsl") != std::string::npos);
    compare_result(p);
    const auto after = p.view.drawn_camera_text();
    p.view.pan(4, 3, 64);
    p.draw();
    CHECK(p.view.drawn_camera_text() != after);
    CHECK(p.view.program_frames() == 2);
}

TEST_CASE("AllRefused") {
    Publication p(3);
    p.draw();
    p.complete();
    p.draw();
    p.feed.revise("fn invalid() { let bad = ; }");
    p.feed.add("broken");
    p.feed.revise("fn invalid() { let next = ; }");
    p.draw();
    p.started();
    p.draw();
    CHECK(p.view.compiling());
    CHECK(p.view.program_frames() > 1);
    const auto before = p.view.generation();
    p.release();
    p.complete(3);
    p.draw();
    CHECK_FALSE(p.view.waiting_for_frame());
    CHECK(p.view.generation() == before + 1);
    CHECK(p.view.program_frames() == 0);
    CHECK(p.feed.states.at("field").state == cd::DrawState::refused);
    CHECK(p.feed.states.at("broken").state == cd::DrawState::refused);
    compare_result(p);
}

TEST_CASE("StoppedBeforeReplacement") {
    Publication p(3);
    p.feed.add("second");
    p.draw();
    p.complete(2);
    // Nothing holds these compiles, thus the draw of their request can already show both programs.
    if (p.view.compiling()) p.draw();
    REQUIRE(p.view.program_frames() == 2);
    p.feed.stop = "field";
    p.draw();
    REQUIRE(p.feed.states.at("field").state == cd::DrawState::stopped);
    p.feed.revise();
    p.draw();
    p.started();
    const auto before = p.view.generation();
    p.release();
    p.complete(3);
    p.draw();
    CHECK(p.view.generation() == before + 1);
    CHECK_FALSE(p.view.waiting_for_frame());
    CHECK(p.feed.states.at("second").frames == 1);
    CHECK(p.feed.states.at("field").error.message.find("Stopped field") != std::string::npos);
}

TEST_CASE("StoppedOnFirstDraw") {
    Publication p(2);
    p.feed.add("second");
    p.feed.stop = "second";
    p.draw();
    p.started();
    p.release();
    p.complete(2);
    p.draw();
    CHECK(p.view.generation() == 1);
    CHECK_FALSE(p.view.waiting_for_frame());
    CHECK(p.feed.states.at("field").frames == 1);
    CHECK(p.feed.states.at("second").state == cd::DrawState::stopped);
    CHECK(p.feed.states.at("second").error.message.find("Stopped second") != std::string::npos);
}

TEST_CASE("A refused resource version releases the first scene and a later version draws") {
    PanelRevision r;
    r.p.release();
    auto& view = r.p.view;
    shape(view, "point");
    r.blueprint.programs.back().panel = "plot";
    r.host.set_resources([&](const auto& name, const auto&, auto, auto* out, auto*) {
        *out = fixture::version("pattern", r.p.feed.values, *r.step);
        if (name == "first" && *r.step == 1) --out->size;
        return true;
    });
    r.host.reconcile(r.blueprint);
    REQUIRE(caliper::source_gate(r.host.feed("plot")->sources()).complete());
    r.p.draw();
    drain(r.p.backend);
    r.p.draw();
    REQUIRE_FALSE(view.compiling());
    REQUIRE(view.shape_runtimes().size() == 1);
    CHECK(view.shape_runtimes().front()->status().draws > 0);
    const auto programs = view.draw_runtimes();
    REQUIRE(programs.size() == 2);
    CHECK(programs[0]->instance().program == "field");
    CHECK(programs[0]->status().frames == 0);
    CHECK(programs[0]->status().draws == 0);
    CHECK(programs[1]->status().draws > 0);
    CHECK_FALSE(view.waiting_for_frame());
    CHECK(view.has_target());
    r.step = 2;
    r.p.draw();
    CHECK(programs[0]->status().resource_step == 2);
    CHECK(programs[0]->status().draws > 0);
}

TEST_CASE("A buffer without a source cannot hold the other programs") {
    PanelRevision r;
    r.p.release();
    r.blueprint.programs.back().panel = "plot";
    auto& bindings = r.blueprint.programs.front().bind;
    SUBCASE("No binding") { bindings.clear(); }
    SUBCASE("A tensor instead of a buffer") { bindings["pattern"] = "live:pattern"; }
    r.host.reconcile(r.blueprint);
    REQUIRE(caliper::source_gate(r.host.feed("plot")->sources()).complete());
    r.p.draw();
    drain(r.p.backend);
    r.p.draw();
    REQUIRE_FALSE(r.p.view.compiling());
    REQUIRE(r.p.view.draw_runtimes().size() == 2);
    CHECK(r.drawn().status().frames == 0);
    CHECK(r.p.view.draw_runtimes().back()->status().draws > 0);
    CHECK(r.p.view.has_target());
}

TEST_CASE("A refused resource of a shape ends the wait for its batch") {
    Publication p;
    p.view.set_draw_feed(nullptr);
    shape(p.view, "line", true);
    cd::PieceBatch batch;
    batch.piece = "lines";
    // The first resource lacks the bytes of its segment. The batch has no later delivery.
    batch.resources = {{"segments", 1, {}}, {"picks", 0, {}}, {"info", 0, {}}};
    p.view.set_piece_batch("line", caliper_scene::Primitive::Lines, &batch);
    p.draw();
    REQUIRE(p.view.shape_runtimes().size() == 1);
    CHECK(p.view.shape_runtimes().front()->status().frames == 0);
    CHECK(p.view.has_target());
}

TEST_CASE("A resize keeps a published scene when a new program has no version") {
    Publication p(2);
    shape(p.view, "point");
    p.draw();
    p.complete();
    p.draw();
    REQUIRE(p.view.has_target());
    p.feed.add("second");
    p.feed.supply = false;
    p.draw();
    p.started();
    p.release();
    p.complete(2);
    p.draw();
    REQUIRE_FALSE(p.view.compiling());
    REQUIRE(p.view.has_target());
    const auto previous = p.view.generation();
    p.draw(128);
    CHECK(p.view.width() == 128);
    CHECK_FALSE(p.view.waiting_for_frame());
    CHECK(p.view.has_target());
    CHECK(p.view.generation() == previous + 1);
    REQUIRE(p.view.shape_runtimes().size() == 1);
    CHECK(p.view.shape_runtimes().front()->status().draws > 0);
    CHECK(p.feed.states.at("field").draws > 0);
    CHECK(p.feed.states.at("second").frames == 0);
}

TEST_CASE("EmptyVersionAfterMissingInput") {
    Publication p;
    auto& piece = p.feed.writers.front().piece;
    auto& pass = piece.draw->passes.front();
    pass.instances_of = "pattern";
    pass.vertices = 3;
    pass.vertex = "field_vertex";
    piece.files["draw.wgsl"] += R"(
@vertex fn field_vertex() -> CaliperFullscreen {
    var result: CaliperFullscreen;
    return result;
}
)";
    p.feed.supply = false;
    p.draw();
    REQUIRE(p.view.compiling());
    p.started();
    p.release();
    p.complete();
    p.draw();
    CHECK_FALSE(p.view.compiling());
    CHECK(p.view.waiting_for_frame());
    CHECK_FALSE(p.view.has_target());
    CHECK(p.view.generation() == 0);
    p.feed.supply = true;
    p.feed.values.clear();
    p.draw();
    CHECK_FALSE(p.view.waiting_for_frame());
    CHECK(p.view.generation() == 1);
    CHECK(p.view.program_step() == p.feed.step);
    CHECK(p.feed.states.at("field").draws == 0);
}

TEST_CASE("ScopeChange") {
    Publication p;
    p.draw();
    REQUIRE(p.view.compiling());
    p.started();
    p.view.set_draw_feed(nullptr);
    p.draw();
    p.release();
    p.feed.revise();
    p.view.set_draw_feed(&p.feed);
    p.draw();
    p.complete();
    // Nothing holds the second compile, thus the draw of its request can already show the program.
    if (p.view.compiling()) p.draw();
    CHECK(p.view.program_frames() == 1);
    CHECK(p.starts == 2);
    CHECK(p.results == 1);
}

TEST_CASE("PinnedAfterEviction") {
    Publication p;
    p.draw();
    REQUIRE(p.view.compiling());
    p.started();
    live::SceneView other(p.backend, nullptr);
    other.set_draw_feed(&p.feed);
    REQUIRE(other.render(64, 64, 1, 0, nullptr));
    p.view.set_draw_feed(nullptr);
    p.draw();
    p.release();
    p.complete();
    REQUIRE(other.render(64, 64, 1, 0, nullptr));
    CHECK(other.program_frames() == 1);
    CHECK(p.starts == 1);
}

TEST_CASE("ExactFirstShape") {
    Publication p(1, false);
    SUBCASE("Interactive layer") { p.backend.scenes->interactive = true; }
    SUBCASE("Offscreen layer") { p.backend.scenes->interactive = false; }
    auto ready = std::make_shared<std::atomic_bool>(false);
    cd::SceneCheck check(ready);
    p.view.set_draw_feed(nullptr);
    shape(p.view, "first");
    {
        cd::SceneCheck::Scope turn(check);
        p.draw();
        p.started();
        CHECK(cd::SceneCheck::pending());
        CHECK_FALSE(ready->load());
        CHECK_FALSE(p.view.has_target());
    }
    p.release();
    drain(p.backend);
    CHECK(ready->load());
    cd::SceneCheck::Scope next(check);
    p.draw();
    CHECK_FALSE(cd::SceneCheck::pending());
    REQUIRE(p.view.shape_runtimes().size() == 1);
    CHECK(p.view.shape_runtimes().front()->status().frames == 1);
    std::vector<std::uint8_t> pixels;
    CHECK(p.view.read_pixels(&pixels, nullptr));
}

TEST_CASE("ExactCheckAndShot") {
    namespace cb = caliper_builder;
    Publication p;
    p.backend.scenes->interactive = false;
    cb::CommandRegistry registry;
    cb::CommandDescriptor check;
    check.name = "blueprint.check";
    check.effect = cb::CommandEffect::read;
    check.brief = check.summary = "Check the scene.";
    check.args = check.result = {{"type", "object"}};
    unsigned samples = 0;
    REQUIRE(registry.add(check, [&](const cb::CommandContext&) {
        cb::CommandOutput out;
        out.read = std::make_shared<cb::CommandOutput::Read>();
        auto images = std::make_shared<cd::SceneCheck>(out.read->ready);
        cd::SceneCheck::Scope turn(*images);
        p.draw();
        CHECK(cd::SceneCheck::pending());
        CHECK_FALSE(p.view.has_target());
        p.view.set_draw_feed(nullptr);
        p.draw();
        out.read->resume = [&, images]() -> std::optional<cb::CommandOutput> {
            cd::SceneCheck::Scope next(*images);
            live::SceneView shot(p.backend, nullptr);
            shot.set_draw_feed(&p.feed);
            REQUIRE(shot.render(64, 64, 1, 0, nullptr));
            REQUIRE_FALSE(cd::SceneCheck::pending());
            REQUIRE(shot.program_frames() == 1);
            std::vector<uint8_t> pixels;
            REQUIRE(shot.read_pixels(&pixels, nullptr));
            ++samples;
            return cb::CommandOutput::ok({{"bytes", pixels.size()}});
        };
        return out;
    }).ok());
    cb::CommandQueue queue(registry);
    queue.bind_to_current_thread([](auto) { return true; });
    cb::CommandInvocation command;
    command.name = check.name;
    auto image = queue.submit(command);
    REQUIRE(queue.drain() == 1);
    p.started();
    command.name = "history.list";
    auto other = queue.submit(command);
    REQUIRE(queue.drain() == 1);
    CHECK(other.get().ok);
    CHECK(samples == 0);
    p.release();
    p.complete();
    REQUIRE(queue.drain() == 1);
    const auto result = image.get();
    REQUIRE(result.ok);
    CHECK(result.result().at("bytes") == 64 * 64 * 4);
    CHECK(samples == 1);
    CHECK(p.starts == 1);
}

struct Surface {
    Surface() {
        ImGui::CreateContext();
        ImPlot::CreateContext();
        ImPlot3D::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {640, 480};
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    }
    ~Surface() {
        ImPlot3D::DestroyContext();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
};

struct LiveScenePanel {
    Surface surface;
    Publication p{1, false};
    CaliperCore core;
    CaliperLiveViewsState store;
    live::View panel{"scene", live::kKindScene};

    LiveScenePanel() {
        core.live_views = &store;
        core.views_bare = true;
        core.canvas_w = int(ImGui::GetIO().DisplaySize.x);
        core.canvas_h = int(ImGui::GetIO().DisplaySize.y);
        panel.scene = std::make_shared<live::SceneHolder>();
        panel.scene->view = std::make_unique<live::SceneView>(p.backend, kWebgpuPrograms);
    }
};

TEST_CASE_FIXTURE(LiveScenePanel, "A live scene returns to the caller window during its first compile") {
    ImGui::NewFrame();
    ImGui::Begin("caller");
    auto* caller = ImGui::GetWindowDrawList();
    live::draw_view(&core, &store, panel);
    REQUIRE(panel.scene->view->compiling());
    p.started();
    CHECK(ImGui::GetWindowDrawList() == caller);
    ImGui::End();
    ImGui::Render();
}

TEST_CASE_FIXTURE(LiveScenePanel, "A camera choice during compilation applies to the first live picture") {
    auto& io = ImGui::GetIO();
    auto& view = *panel.scene->view;
    const auto camera = pinhole();
    REQUIRE(view.apply(camera, nullptr));

    auto draw = [&] {
        ImGui::NewFrame();
        live::draw_view(&core, &store, panel);
        ImGui::Render();
    };
    draw();
    p.started();
    const auto* window = ImGui::FindWindowByName(live::window_label(panel).c_str());
    REQUIRE(window);
    const ImVec2 center = window->InnerRect.GetCenter();
    io.AddMousePosEvent(center.x, center.y);
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
    draw();
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
    draw();
    const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
    REQUIRE(popups.Size == 1);
    REQUIRE(popups.back().Window);
    ImGui::ActivateItemByID(popups.back().Window->GetID("Look through eye"));
    draw();
    CHECK(view.looking_through() == camera.path);
    CHECK(view.waiting_for_frame());
    CHECK_FALSE(panel.geo_valid);
    CHECK_FALSE(view.has_target());

    p.release();
    drain(p.backend);
    draw();
    REQUIRE(view.has_target());
    CHECK(view.drawn_camera_text() == "pinhole");
    CHECK(panel.geo_valid);
    CHECK(panel.geo_text.find("through eye") != std::string::npos);
}

TEST_CASE("RequestedProgramStatus") {
    namespace cb = caliper_builder;
    Surface surface;
    Publication p(2);
    fixture::Sink sink;
    struct Source final : caliper_host::BlueprintPanelSource {
        cb::PanelData resolve(const cs::Blueprint&, std::string_view) override {
            return blueprint_test::data({}, cs::Primitive::scene);
        }
    } source;
    caliper_host::BlueprintTextures textures;
    caliper_host::BlueprintRuntime runtime(textures);
    runtime.set_scene_layer([&](auto*, auto** backend, auto** programs, auto*) {
        *backend = &p.backend;
        *programs = kWebgpuPrograms;
        return true;
    });
    runtime.set_source(&source);
    runtime.set_instruments(&sink, nullptr);
    cs::Blueprint bp;
    bp.panels.push_back({"p", cs::Primitive::scene});
    auto& piece = bp.pieces.emplace_back();
    piece.name = "field";
    auto& draw = piece.draw.emplace();
    draw.camera = cs::CameraMode::none;
    draw.passes.emplace_back().fragment = "field";
    piece.files["draw.wgsl"] = "@fragment fn field() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }";
    auto& program = bp.programs.emplace_back();
    program.id = "field";
    program.panel = "p";
    auto request = [&] {
        piece.hash = cb::programs::piece_hash(piece);
        program.piece = cs::PieceRef{piece.name, piece.version, piece.hash, cs::PieceFrom::inline_piece};
        runtime.set_blueprint(bp);
    };
    auto status = [&] {
        cb::CommandInvocation inv;
        inv.name = "program.status";
        inv.args = {{"id", program.id}};
        const auto* descriptor = cb::find_command_descriptor(inv.name);
        REQUIRE(descriptor);
        auto out = cb::program_command({inv, *descriptor}, bp, nullptr, caliper_host::app_draw_status_host());
        REQUIRE_FALSE(out.error);
        return out.result.at("programs").at(0).at("draw");
    };

    // The panel installs the app's feed on its scene view.
    request();
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("Scene");
    runtime.draw(ImRect({0, 0}, ImGui::GetIO().DisplaySize), {});
    ImGui::End();
    ImGui::Render();
    auto* view = runtime.scene_view_of("p");
    REQUIRE(view);
    REQUIRE(view->draw_feed());
    auto frame = [&] {
        view->poll();
        REQUIRE(view->render(64, 64, 1, 0, nullptr));
    };
    drain(p.backend);
    frame();
    REQUIRE(status().at("state") == "running");
    sink.events.clear();

    // Use the limits of a library piece that declares both.
    const auto* grid = cd::library_piece("heat_grid");
    REQUIRE(grid);
    draw.frame_ms = grid->draw->frame_ms;
    draw.memory_mb = grid->draw->memory_mb;
    bool refused = false;
    SUBCASE("Compiled") {}
    SUBCASE("The replacement leaves review") {
        bp.provenance.foreign = true;
        request();
        REQUIRE(status().at("state") == "review");
        bp.provenance.reviewed = {{cs::program_target(program), piece.hash.substr(piece.hash.find(':') + 1)}};
    }
    SUBCASE("Refused") {
        refused = true;
        piece.files["draw.wgsl"] += "\nfn invalid() { let bad = ; }\n";
    }
    request();
    cd::DrawStatus waiting;
    waiting.frame_limit_ms = draw.frame_ms.value();
    waiting.memory_limit_bytes = std::uint64_t(draw.memory_mb.value()) << 20;
    CHECK(status() == cd::draw_status_json(waiting));
    frame();
    REQUIRE(view->compiling());
    p.started();
    frame();
    CHECK(status() == cd::draw_status_json(waiting));
    CHECK(sink.events.empty());
    p.release();
    drain(p.backend);
    frame();
    CHECK(status().at("state") == (refused ? "refused" : "running"));
    REQUIRE(sink.events.size() == 1);
    CHECK(sink.events.front().fields.at("change") == (refused ? "refused" : "compiled"));
    frame();
    CHECK(sink.events.size() == 1);
    runtime.set_blueprint({});
}

TEST_CASE("RefusedShapeNote") {
    Surface surface;
    Publication p(1, false);
    p.refuse_shape = true;
    live::UiSceneHost host;
    host.set_backend(&p.backend, gfx::shaders::kWebgpuPrograms);
    caliper_ui::UiSceneOpts opts;
    opts.interactive = false;
    auto draw = [&] {
        REQUIRE(host.begin_viewport("plot", "scene", {}, {64, 64}, opts, {}, {}).ok);
        const float x = 0, y = 0;
        caliper_ui::UiScenePoints point;
        point.count = 1;
        point.xs = &x;
        point.ys = &y;
        host.stage_points("trail", point);
        return host.finish_viewport(nullptr);
    };
    REQUIRE(draw().waiting);
    auto* view = host.viewport_scene("plot", "scene");
    REQUIRE(view);
    REQUIRE(view->shape_counts().pieces == 1);
    p.started();
    CHECK(view->notes().empty());
    p.release();
    drain(p.backend);
    CHECK_FALSE(draw().waiting);
    REQUIRE_FALSE(view->notes().empty());
    CHECK(view->notes().back().find("trail") != std::string::npos);
    CHECK(view->notes().back().find("Shape compile failed.") != std::string::npos);
}

TEST_CASE("CloseDuringCompile") {
    Surface surface;
    Publication p;
    {
        live::UiSceneHost host;
        host.set_backend(&p.backend, gfx::shaders::kWebgpuPrograms);
        host.set_draw_feed_resolver([&](const auto&) { return &p.feed; });
        REQUIRE(host.begin_viewport("plot", "scene", {}, {64, 64}, {}, {}, {}).ok);
        REQUIRE(host.finish_viewport(nullptr).waiting);
        REQUIRE(host.viewport_scene("plot", "scene"));
        REQUIRE(host.viewport_scene("plot", "scene")->compiling());
        p.started();
        host.reset();
        CHECK_FALSE(host.viewport_scene("plot", "scene"));
    }
    p.started();
    p.release();
    // The last owner joins the worker before the device goes away.
    p.backend.scenes->compiler.reset();
    CHECK(p.built);
    CHECK(p.layout.expired());
    CHECK(p.results == 0);
    CHECK(p.feed.states.empty());
    CHECK(p.backend.submitted().empty());
}

TEST_CASE("PieceControlsDuringCompile") {
    Publication p(1, false);
    Surface surface;
    live::UiSceneHost scenes;
    scenes.set_backend(&p.backend, gfx::shaders::kWebgpuPrograms);
    caliper_ui::UiPanelHost host{caliper_ui::UiPanelHost::Mode::Live};
    host.set_scene_provider(&scenes);
    host.set_piece("plot", "piece", R"luau(
local edits = 0
return {draw = function(ctx: UiContext)
    if scene.begin("scene", 120, 100, {interactive=false}) then
        scene.lines("edge", {xs = {-1, 1}, ys = {0, 0}, width = 2})
        scene.finish()
    end
    if ui.button("Edit " .. tostring(edits)) then
        edits += 1
        state.set("count", edits)
    end
    ui.text("Count " .. tostring(edits))
end }
)luau");
    caliper_ui::UiFrameInput input;
    input.panel_id = "plot";
    input.states = {{"count", 0}};
    ImVec2 mouse{2, 2};
    int edits = 0;
    auto publish = [&](bool down) {
        for (;;) {
            auto& io = ImGui::GetIO();
            io.AddMousePosEvent(mouse.x, mouse.y);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::Begin("piece", nullptr, ImGuiWindowFlags_NoDecoration);
            ++input.frame;
            auto out = host.draw({12, 12}, {300, 260}, input, {});
            ImGui::End();
            ImGui::Render();
            for (auto* texture : ImGui::GetPlatformIO().Textures) {
                if (texture->Status == ImTextureStatus_WantCreate || texture->Status == ImTextureStatus_WantUpdates) {
                    texture->SetTexID(reinterpret_cast<ImTextureID>(texture));
                    texture->SetStatus(ImTextureStatus_OK);
                }
            }
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            for (const auto& change : out.state_writes) if (change.id == "count") {
                CHECK(change.value == 1);
                ++edits;
            }
            if (out.published && !host.busy() && !host.has_ready_live_frame()) return out;
        }
    };
    const auto first = publish(false);
    const auto button = std::find_if(first.widgets.begin(), first.widgets.end(),
        [](const auto& widget) { return widget.label == "Edit 0"; });
    REQUIRE(button != first.widgets.end());
    REQUIRE(p.backend.scenes->compiler);
    p.started();
    auto* view = scenes.viewport_scene("plot", "scene");
    REQUIRE(view);
    REQUIRE(view->shape_counts().pieces == 1);
    CHECK_FALSE(view->has_target());
    mouse = {button->rect[0] + button->rect[2] / 2, button->rect[1] + button->rect[3] / 2};
    publish(true);
    publish(false);
    const auto next = publish(false);
    CHECK(edits == 1);
    CHECK(std::any_of(next.widgets.begin(), next.widgets.end(),
        [](const auto& widget) { return widget.label == "Edit 1"; }));
    p.started();
    CHECK_FALSE(view->has_target());
    p.release();
    drain(p.backend);
    publish(false);
    CHECK(view->has_target());
    CHECK(p.shapes.count("lines") == 1);
    CHECK(p.shapes.count("frustum") == 1);
}
}  // namespace
