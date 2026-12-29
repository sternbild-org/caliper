// The writes of a UI piece that reach the draw programs of the same frame, with no card, no journal line and no undo step. A
// command to the run still goes through the queue and its review card.
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/catalog_providers/catalog_providers.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/interface_engine/luau_checks.h"
#include "runtime/live/live_scene.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_source.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"
#include "runtime/blueprint_runtime/tests/inline_ui_piece.h"

#include <caliper/live.h>
#include <compute/programs/pieces.h>
#include <core/blueprint/format.h>
#include <core/commands/journal.h>
#include <core/session/events.h>
#include <core/session/history.h>
#include <core/session/run_control.h>
#include <core/session/session.h>
#include <core/session/values.h>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace blueprint_test;
using caliper_host::BlueprintOffscreen;
using caliper_host::BlueprintRuntime;

namespace {

blueprint::Piece make_gain_draw_piece() {
    blueprint::Piece p;
    p.name = "gain_fill";
    p.version = 1;
    p.description = "Fullscreen color modulated by params.gain";
    blueprint::PieceParam gain;
    gain.name = "gain";
    gain.type = blueprint::ParamType::f32;
    gain.default_value = 0.0;
    gain.min = 0.0;
    gain.max = 1.0;
    p.params.push_back(gain);
    blueprint::Draw draw;
    draw.camera = blueprint::CameraMode::none;
    blueprint::DrawPass pass;
    pass.kind = blueprint::PassKind::render;
    pass.fragment = "fill";
    draw.passes.push_back(pass);
    p.draw = draw;
    p.files["draw.wgsl"] = R"(
@fragment
fn fill(in: CaliperFullscreen) -> @location(0) vec4<f32> {
    let g = clamp(params.gain, 0.0, 1.0);
    return vec4<f32>(g, 0.25, 1.0 - g, 1.0);
}
)";
    p.hash = caliper_builder::programs::piece_hash(p);
    return p;
}

blueprint::Piece make_cursor_draw_piece() {
    blueprint::Piece p;
    p.name = "cursor_fill";
    p.version = 1;
    p.description = "Fullscreen color encoding caliper_view.step and kept resource version";
    blueprint::Resource val;
    val.id = "val";
    val.layout.element = "f32";
    val.count = 4;
    val.publish = true;
    val.keep = 16;
    p.resources.push_back(val);
    blueprint::Derive derive;
    blueprint::DerivePass dpass;
    dpass.entry = "noop";
    dpass.workgroups = {1, 1, 1};
    dpass.writes = {"val"};
    derive.passes.push_back(dpass);
    p.derive = derive;
    blueprint::Draw draw;
    draw.camera = blueprint::CameraMode::none;
    blueprint::DrawPass pass;
    pass.kind = blueprint::PassKind::render;
    pass.fragment = "fill";
    draw.passes.push_back(pass);
    p.draw = draw;
    p.files["derive.wgsl"] = R"(
@compute @workgroup_size(1)
fn noop(@builtin(global_invocation_id) id: vec3<u32>) {
    if (id.x == 0u) {
        val[0] = 0.0;
    }
}
)";
    p.files["draw.wgsl"] = R"(
@fragment
fn fill(in: CaliperFullscreen) -> @location(0) vec4<f32> {
    let r = clamp(f32(caliper_view.step.x) / 50.0, 0.0, 1.0);
    let g = clamp(val[0], 0.0, 1.0);
    let b = select(0.0, 1.0, caliper_view.step.w != 0u);
    return vec4<f32>(r, g, b, 1.0);
}
)";
    p.hash = caliper_builder::programs::piece_hash(p);
    return p;
}

std::size_t journal_event_count(const caliper_builder::Session& ses) {
    return caliper_builder::read_journal(ses.workspace() + "/journal/commands.jsonl").events.size();
}

caliper_builder::TensorData scalar_f32_tensor(float v) {
    caliper_builder::TensorResult r = caliper_builder::TensorData::allocate(caliper_builder::DType::f32, {1});
    REQUIRE(r.error.ok());
    *reinterpret_cast<float*>(r.tensor.mutable_data()) = v;
    return r.tensor;
}

void keep_f32_resource(caliper_builder::StepHistory& history, const std::string& prog_id,
                       const std::string& resource_id, std::int64_t step, float v0) {
    std::vector<float> vals = {v0, 0.0f, 0.0f, 0.0f};
    auto bytes = std::make_shared<std::vector<std::uint8_t>>(vals.size() * sizeof(float));
    std::memcpy(bytes->data(), vals.data(), bytes->size());
    caliper_builder::ResourceVersion rv;
    rv.step = step;
    rv.count = static_cast<std::uint32_t>(vals.size());
    rv.stride = static_cast<std::uint32_t>(sizeof(float));
    rv.bytes = std::move(bytes);
    history.append_resource(prog_id, resource_id, 16, {}, std::move(rv));
}

struct StubRunControl final : caliper_builder::RunControl {
    caliper_builder::RunState st;
    int pause_calls = 0;
    int set_param_calls = 0;

    StubRunControl() {
        st.attached = true;
        st.state = "running";
        st.step = 10;
        caliper_builder::RunParam lr;
        lr.name = "lr";
        lr.type = "float";
        lr.value = 0.01;
        lr.min = 0.0;
        lr.max = 1.0;
        st.params.push_back(lr);
    }
    caliper_builder::RunState state() override { return st; }
    caliper_builder::Error set_param(const std::string&, const nlohmann::json&) override {
        ++set_param_calls;
        return {};
    }
    caliper_builder::Error run_action(const std::string&) override { return {}; }
    caliper_builder::Error pause(caliper_builder::RunPauseOp, std::int64_t) override {
        ++pause_calls;
        return {};
    }
};

}  // namespace

TEST_SUITE("gpu") {

TEST_CASE("continuous channel: same-frame state.set reaches WGSL params in both layout orders with zero cards, journal, or undo") {
    BlueprintOffscreen* c = canvas();
    if (!c) return;

    const std::string ui_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        if ctx.frame >= 3 and ctx.frame <= 32 then
            local k = ctx.frame - 2
            state.set("gain", k / 30.0)
            -- Out-of-bounds and wrong-type writes must be safely refused without corrupting ValueStore.
            state.set("gain", 99.0)
            state.set("gain", "not_a_number")
        elseif ctx.frame == 33 then
            -- Rewriting the identical value must not spam redundant state events.
            state.set("gain", 1.0)
        end
        local g = state.get("gain")
        ui.text("gain=" .. tostring(g))
    end,
}
)luau";

    const blueprint::Piece ui_piece = make_inline_ui_piece("gain_driver", ui_src);
    const blueprint::Piece draw_piece = make_gain_draw_piece();

    for (bool ui_first : {true, false}) {
        CAPTURE(ui_first);
        const std::string ws = fresh_dir(ui_first ? "channel-state-ui-first" : "channel-state-scene-first");
        auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), ws, {});
        REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
        std::unique_ptr<caliper_builder::Session> ses = std::move(opened.session);

        blueprint::Blueprint bp = parse(std::string(R"(caliper_blueprint = 4
[[state]]
id = "gain"
type = "number"
default = 0.0
min = 0.0
max = 1.0

[[panel]]
id = "ctrl"
primitive = "ui"
title = "Control"

[[panel]]
id = "view"
primitive = "scene"
title = "View"

[layout]
split = "horizontal"
children = )") + (ui_first ? "[\"ctrl\", \"view\"]" : "[\"view\", \"ctrl\"]") + "\n");

        bp.pieces.push_back(ui_piece);
        bp.pieces.push_back(draw_piece);

        blueprint::Program ui_prog;
        ui_prog.id = "p_ctrl";
        ui_prog.panel = "ctrl";
        ui_prog.piece = blueprint::PieceRef{ui_piece.name, ui_piece.version, ui_piece.hash, blueprint::PieceFrom::inline_piece};
        bp.programs.push_back(ui_prog);

        blueprint::Program draw_prog;
        draw_prog.id = "p_view";
        draw_prog.panel = "view";
        draw_prog.piece = blueprint::PieceRef{draw_piece.name, draw_piece.version, draw_piece.hash, blueprint::PieceFrom::inline_piece};
        blueprint::Reference gain_ref;
        gain_ref.kind = blueprint::Reference::Kind::state;
        gain_ref.target = "gain";
        draw_prog.params["gain"] = gain_ref;
        bp.programs.push_back(draw_prog);

        ok(*ses, "blueprint.new");
        ok(*ses, "blueprint.set_text", {{"text", blueprint::to_toml(bp)}});
        const blueprint::Blueprint open_bp = ses->open_blueprint()->blueprint;

        const std::size_t journal_before = journal_event_count(*ses);
        const std::size_t undo_before = ses->registry().history_state(1000).undo.size();

        caliper_host::SessionPanelSource source(*ses);
        std::unique_ptr<BlueprintRuntime> rt;
        c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
        rt->set_scene_layer(canvas_layer(c));
        rt->set_source(&source);
        rt->set_instruments(&ses->events(), nullptr);
        rt->set_instrument_state(&ses->values(), &ses->history());
        rt->set_blueprint(open_bp);

        // Two warm-up frames so the scene view initializes and compiles the WGSL piece.
        render(640, 320, [&](const ImRect& area) { rt->draw(area, c->look()); }, 2);
        caliper_live_views::SceneView* view = rt->scene_view_of("view");
        REQUIRE(view != nullptr);
        REQUIRE(view->draw_runtimes().size() == 1);
        REQUIRE_MESSAGE(view->draw_runtimes()[0]->status().state == caliper_draw::DrawState::running,
                        view->draw_runtimes()[0]->status().error.code << ": "
                                                                      << view->draw_runtimes()[0]->status().error.message);

        // 30-frame continuous drag: each frame k = 1..30 writes gain = k / 30.0.
        for (int k = 1; k <= 30; ++k) {
            CAPTURE(k);
            render(640, 320, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
            const double expected_gain = static_cast<double>(k) / 30.0;

            const nlohmann::json store_val = ses->values().value(gain_ref);
            REQUIRE(store_val.is_number());
            CHECK(store_val.get<double>() == doctest::Approx(expected_gain).epsilon(1e-6));

            // No un-applied state writes left to submit to CommandQueue.
            CHECK(rt->take_ui_state_writes().empty());

            // Read back the rendered GPU pixels from the exact same frame!
            std::vector<std::uint8_t> rgba;
            std::string why;
            REQUIRE_MESSAGE(view->read_pixels(&rgba, &why), why);
            const std::uint32_t cx = view->width() / 2;
            const std::uint32_t cy = view->height() / 2;
            const std::size_t off = (static_cast<std::size_t>(cy) * view->width() + cx) * 4;
            REQUIRE(off + 3 < rgba.size());
            const int got_r = rgba[off + 0];
            const int got_b = rgba[off + 2];
            const int exp_r = static_cast<int>(std::lround(expected_gain * 255.0));
            const int exp_b = static_cast<int>(std::lround((1.0 - expected_gain) * 255.0));
            CHECK(std::abs(got_r - exp_r) <= 2);
            CHECK(std::abs(got_b - exp_b) <= 2);
        }

        // Frame 33 rewrites the identical gain = 1.0: verify zero redundant state events.
        const std::uint64_t seq_after_drag =
            ses->events().read(0, caliper_builder::EventFilter{{caliper_builder::EventKind::state}, {}}, 1024).cursor;
        render(640, 320, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
        const auto noop_state_events =
            ses->events().read(seq_after_drag, caliper_builder::EventFilter{{caliper_builder::EventKind::state}, {}}, 64);
        CHECK(noop_state_events.events.empty());

        CHECK(ses->registry().pending_approvals().empty());
        CHECK(journal_event_count(*ses) == journal_before);
        CHECK(ses->registry().history_state(1000).undo.size() == undo_before);
        c->with_context([&] { rt.reset(); });
    }
}

TEST_CASE("continuous channel: same-frame cursor.set and cursor.step scrub updates history, ValueStore, DrawHost, and sibling panels") {
    BlueprintOffscreen* c = canvas();
    if (!c) return;

    // Frame 3..7 scrub across kept steps {10, 20, 30, 40, 50}:
    // frame 3: cursor.set(10) -> step 10, live=false
    // frame 4: cursor.set(30) -> step 30, live=false
    // frame 5: cursor.step(-1) -> step 20, live=false
    // frame 6: cursor.set(40) -> step 40, live=false
    // frame 7: cursor.follow() -> step 50, live=true
    const std::string ui_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        if ctx.frame == 3 then
            cursor.set(10)
        elseif ctx.frame == 4 then
            cursor.set(30)
        elseif ctx.frame == 5 then
            cursor.step(-1)
        elseif ctx.frame == 6 then
            cursor.set(40)
        elseif ctx.frame == 7 then
            cursor.follow()
        elseif ctx.frame == 8 then
            -- Redundant cursor.follow() while already live must emit zero cursor events.
            cursor.follow()
        end
        local c = cursor.get()
        ui.text("step=" .. tostring(c.step))
    end,
}
)luau";

    const blueprint::Piece ui_piece = make_inline_ui_piece("cursor_scrubber", ui_src);
    const blueprint::Piece draw_piece = make_cursor_draw_piece();

    struct Expect {
        std::int64_t step;
        bool live;
    };
    const std::vector<Expect> expected = {
        {10, false},
        {30, false},
        {20, false},
        {40, false},
        {50, true},
    };

    for (bool ui_first : {true, false}) {
        CAPTURE(ui_first);
        const std::string ws = fresh_dir(ui_first ? "channel-cursor-ui-first" : "channel-cursor-scene-first");
        auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), ws, {});
        REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
        std::unique_ptr<caliper_builder::Session> ses = std::move(opened.session);
        caliper_host::CatalogProviders providers = caliper_host::register_catalog_providers(*ses, nullptr, nullptr);
        REQUIRE_MESSAGE(providers.error.ok(), providers.error.message);
        REQUIRE(providers.live);

        const float latest_val = 50.0f;
        caliper_host::LiveCatalog::ViewFrame vf;
        vf.name = "act";
        vf.kind = CALIPER_LIVE_KIND_HEATMAP;
        vf.updates = 1;
        vf.has_payload = true;
        vf.dtype = caliper_builder::DType::f32;
        vf.shape = {1};
        vf.data = reinterpret_cast<const std::uint8_t*>(&latest_val);
        vf.payload_bytes = sizeof(latest_val);
        providers.live->apply(true, "cursor-scrub-test", {vf});

        blueprint::Blueprint bp = parse(std::string(R"(caliper_blueprint = 4
[[source]]
id = "act"
catalog = "live:act"
history = 16

[[panel]]
id = "scrubber"
primitive = "ui"
title = "Scrubber"

[[panel]]
id = "view"
primitive = "scene"
title = "View"

[[panel]]
id = "probe"
primitive = "text"
title = "Probe"
bind = { value = "act" }

[layout]
split = "horizontal"
children = )") + (ui_first ? "[\"scrubber\", \"view\", \"probe\"]" : "[\"probe\", \"view\", \"scrubber\"]") + "\n");

        bp.pieces.push_back(ui_piece);
        bp.pieces.push_back(draw_piece);

        blueprint::Program ui_prog;
        ui_prog.id = "p_scrub";
        ui_prog.panel = "scrubber";
        ui_prog.piece = blueprint::PieceRef{ui_piece.name, ui_piece.version, ui_piece.hash, blueprint::PieceFrom::inline_piece};
        bp.programs.push_back(ui_prog);

        blueprint::Program draw_prog;
        draw_prog.id = "p_view";
        draw_prog.panel = "view";
        draw_prog.piece = blueprint::PieceRef{draw_piece.name, draw_piece.version, draw_piece.hash, blueprint::PieceFrom::inline_piece};
        bp.programs.push_back(draw_prog);

        ok(*ses, "blueprint.new");
        ok(*ses, "blueprint.set_text", {{"text", blueprint::to_toml(bp)}});
        const blueprint::Blueprint open_bp = ses->open_blueprint()->blueprint;

        // Populate both kept source snapshots and kept piece resource versions at steps 10..50.
        for (std::int64_t s : {10, 20, 30, 40, 50}) {
            ses->history().append("live:act", s, scalar_f32_tensor(static_cast<float>(s)));
            keep_f32_resource(ses->history(), "p_view", "val", s, static_cast<float>(s) / 50.0f);
        }
        ses->values().set_cursor(ses->history().cursor());

        const std::size_t journal_before = journal_event_count(*ses);
        const std::size_t undo_before = ses->registry().history_state(1000).undo.size();

        caliper_host::SessionPanelSource source(*ses);
        std::unique_ptr<BlueprintRuntime> rt;
        c->with_context([&] { rt = std::make_unique<BlueprintRuntime>(c->textures()); });
        rt->set_scene_layer(canvas_layer(c));
        rt->set_source(&source);
        rt->set_instruments(&ses->events(), nullptr);
        rt->set_instrument_state(&ses->values(), &ses->history());
        rt->set_blueprint(open_bp);

        // Two warm-up frames at live step 50.
        render(900, 300, [&](const ImRect& area) { rt->draw(area, c->look()); }, 2);
        caliper_live_views::SceneView* view = rt->scene_view_of("view");
        REQUIRE(view != nullptr);
        REQUIRE(view->draw_runtimes().size() == 1);
        REQUIRE_MESSAGE(view->draw_runtimes()[0]->status().state == caliper_draw::DrawState::running,
                        view->draw_runtimes()[0]->status().error.code << ": "
                                                                      << view->draw_runtimes()[0]->status().error.message);

        blueprint::Reference cursor_step_ref;
        cursor_step_ref.kind = blueprint::Reference::Kind::state;
        cursor_step_ref.target = blueprint::kCursorState;
        cursor_step_ref.field = "step";

        for (std::size_t i = 0; i < expected.size(); ++i) {
            const Expect ex = expected[i];
            CAPTURE(i);
            CAPTURE(ex.step);
            CAPTURE(ex.live);
            render(900, 300, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);

            // 1. StepHistory cursor updated on the exact same frame.
            CHECK(ses->history().cursor().step == ex.step);
            CHECK(ses->history().cursor().live == ex.live);

            // 2. ValueStore cursor state updated on the exact same frame.
            CHECK(ses->values().value(cursor_step_ref) == ex.step);

            // 3. DrawHost kept resource version and caliper_view.step updated on the exact same frame.
            CHECK(view->draw_runtimes()[0]->status().resource_step == ex.step);
            std::vector<std::uint8_t> rgba;
            std::string why;
            REQUIRE_MESSAGE(view->read_pixels(&rgba, &why), why);
            const std::uint32_t cx = view->width() / 2;
            const std::uint32_t cy = view->height() / 2;
            const std::size_t off = (static_cast<std::size_t>(cy) * view->width() + cx) * 4;
            REQUIRE(off + 3 < rgba.size());
            const int exp_ch = static_cast<int>(std::lround((static_cast<double>(ex.step) / 50.0) * 255.0));
            const int exp_live = ex.live ? 255 : 0;
            CHECK(std::abs(static_cast<int>(rgba[off + 0]) - exp_ch) <= 2);  // caliper_view.step.x
            CHECK(std::abs(static_cast<int>(rgba[off + 1]) - exp_ch) <= 2);  // kept resource val[0]
            CHECK(std::abs(static_cast<int>(rgba[off + 2]) - exp_live) <= 2); // caliper_view.step.w (live)

            // 4. Sibling panel ("probe") resolved kept snapshot for ex.step on the exact same frame.
            const caliper_host::PreparedPanel* probe = rt->prepared("probe");
            REQUIRE(probe != nullptr);
            CHECK(probe->text.has_value);
            REQUIRE(probe->text.value_json.is_number());
            CHECK(probe->text.value_json.get<double>() == doctest::Approx(static_cast<double>(ex.step)));
        }

        // Verify 5 cursor events emitted with origin "ui", and frame 8 no-op follow emits 0 more.
        const auto scrub_events =
            ses->events().read(0, caliper_builder::EventFilter{{caliper_builder::EventKind::cursor}, {}}, 64);
        CHECK(scrub_events.events.size() == 5);
        for (const auto& ev : scrub_events.events) CHECK(ev.origin == "ui");
        render(900, 300, [&](const ImRect& area) { rt->draw(area, c->look()); }, 1);
        const auto noop_cursor_events = ses->events().read(
            scrub_events.cursor, caliper_builder::EventFilter{{caliper_builder::EventKind::cursor}, {}}, 64);
        CHECK(noop_cursor_events.events.empty());

        CHECK(ses->registry().pending_approvals().empty());
        CHECK(journal_event_count(*ses) == journal_before);
        CHECK(ses->registry().history_state(1000).undo.size() == undo_before);

        c->with_context([&] { rt.reset(); });
        caliper_host::unregister_catalog_providers(*ses);
    }
}

}  // TEST_SUITE("gpu")

TEST_CASE("continuous channel: cmd.run run.pause and run.set_param from UI piece still queue with agent/piece and trigger review cards") {
    const std::string ui_src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        if ctx.frame == 1 then
            state.set("gain", 0.5)
            cmd.run("run.pause", { op = "pause" })
            cmd.run("run.set_param", { name = "lr", value = 0.001 })
        end
        ui.text("cmds")
    end,
}
)luau";

    const blueprint::Piece ui_piece = make_inline_ui_piece("cmd_review_driver", ui_src);
    const std::string ws = fresh_dir("channel-review-cards");
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), ws, {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    std::unique_ptr<caliper_builder::Session> ses = std::move(opened.session);
    StubRunControl run_ctrl;
    ses->set_run_control(&run_ctrl);

    blueprint::Blueprint bp = parse(R"(caliper_blueprint = 4
[[state]]
id = "gain"
type = "number"
default = 0.0
min = 0.0
max = 1.0

[[panel]]
id = "ctrl"
primitive = "ui"
title = "Control"
)");
    bp.pieces.push_back(ui_piece);
    blueprint::Program ui_prog;
    ui_prog.id = "p_ctrl";
    ui_prog.panel = "ctrl";
    ui_prog.piece = blueprint::PieceRef{ui_piece.name, ui_piece.version, ui_piece.hash, blueprint::PieceFrom::inline_piece};
    bp.programs.push_back(ui_prog);

    ok(*ses, "blueprint.new");
    ok(*ses, "blueprint.set_text", {{"text", blueprint::to_toml(bp)}});
    const blueprint::Blueprint open_bp = ses->open_blueprint()->blueprint;

    // Minimal headless ImGui context for BlueprintRuntime::draw().
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(640.0f, 360.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* font_px = nullptr;
    int font_w = 0, font_h = 0;
    io.Fonts->GetTexDataAsRGBA32(&font_px, &font_w, &font_h);

    caliper_host::BlueprintTextures textures;
    caliper_host::SessionPanelSource source(*ses);
    BlueprintRuntime rt(textures);
    rt.set_source(&source);
    rt.set_instruments(&ses->events(), ses->run_control());
    rt.set_instrument_state(&ses->values(), &ses->history());
    rt.set_blueprint(open_bp);

    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(640.0f, 360.0f));
    ImGui::Begin("##review_test", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    rt.draw(ImRect(ImVec2(0.0f, 0.0f), ImVec2(640.0f, 360.0f)), caliper_host::BlueprintLook{});
    ImGui::End();
    ImGui::Render();

    // state.set applied directly during draw(): ValueStore updated, no state writes left for queue.
    blueprint::Reference gain_ref;
    gain_ref.kind = blueprint::Reference::Kind::state;
    gain_ref.target = "gain";
    CHECK(ses->values().value(gain_ref) == doctest::Approx(0.5));
    CHECK(rt.take_ui_state_writes().empty());

    // cmd.run calls stay in take_ui_commands() and route through CommandQueue as agent/piece -> review cards!
    const auto cmds = rt.take_ui_commands();
    REQUIRE(cmds.size() == 2);
    CHECK(cmds[0].command.name == "run.pause");
    CHECK(cmds[1].command.name == "run.set_param");

    for (const auto& uc : cmds) {
        caliper_builder::CommandInvocation inv;
        inv.name = uc.command.name;
        inv.args = uc.command.args;
        inv.origin = caliper_builder::CommandOrigin::agent;
        inv.client = "piece";
        ses->queue().submit(std::move(inv));
    }
    ses->queue().drain();

    const auto pending = ses->registry().pending_approvals();
    REQUIRE(pending.size() == 2);
    CHECK(pending[0].invocation.name == "run.pause");
    CHECK(pending[0].invocation.origin == caliper_builder::CommandOrigin::agent);
    CHECK(pending[0].invocation.client == "piece");
    CHECK(pending[1].invocation.name == "run.set_param");
    CHECK(pending[1].invocation.origin == caliper_builder::CommandOrigin::agent);
    CHECK(pending[1].invocation.client == "piece");
    CHECK(run_ctrl.pause_calls == 0);
    CHECK(run_ctrl.set_param_calls == 0);

    ses->set_run_control(nullptr);
    ImGui::DestroyContext(ctx);
}
