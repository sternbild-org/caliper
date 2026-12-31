// ImNodes Pool, Graph Edit Plans, and Draft Replies
#include "support/builder/node_editor_case_fixtures.h"

#include "app/builder/builder_pane.h"
#include "app/builder/node_editor_edit.h"
#include "runtime/interface_engine/luau_checks.h"

#include <compute/programs/pieces.h>
#include <core/blueprint/format.h>
#include <core/blueprint/validate.h>
#include <core/commands/command.h>
#include <doctest/doctest.h>
#include <imgui.h>
#include <imnodes.h>
#include <imnodes_internal.h>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <future>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace caliper_host;
namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;
using caliper_test::node_editor::HeadlessImGui;
using caliper_test::node_editor::ReadOnlyMemoryPort;
using caliper_test::node_editor::SessionGraphRig;
using caliper_test::node_editor::open_session_rig;

TEST_CASE("node_editor: imnodes pool destruction clears stale node/link selection and click interaction") {
    HeadlessImGui ui(800.0f, 600.0f);
    ImNodes::SetImGuiContext(ImGui::GetCurrentContext());
    ImNodesContext* ctx = ImNodes::CreateContext();
    ImNodesEditorContext* editor = ImNodes::EditorContextCreate();
    ImNodes::SetCurrentContext(ctx);
    ImNodes::EditorContextSet(editor);

    auto run_editor_frame = [&](bool include_first, bool include_replacement) {
        ImGuiIO& io = ImGui::GetIO();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("##imnodes_pool_test", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        ImNodes::BeginNodeEditor();
        if (include_first) {
            ImNodes::BeginNode(101);
            ImNodes::BeginOutputAttribute(201);
            ImGui::TextUnformatted("out");
            ImNodes::EndOutputAttribute();
            ImNodes::EndNode();
        }
        ImNodes::BeginNode(102);
        ImNodes::BeginInputAttribute(202);
        ImGui::TextUnformatted("in");
        ImNodes::EndInputAttribute();
        ImNodes::EndNode();
        if (include_replacement) {
            ImNodes::BeginNode(103);
            ImNodes::BeginOutputAttribute(203);
            ImGui::TextUnformatted("rep");
            ImNodes::EndOutputAttribute();
            ImNodes::EndNode();
        }
        if (include_first) ImNodes::Link(301, 201, 202);
        if (include_replacement) ImNodes::Link(302, 203, 202);
        ImNodes::EndNodeEditor();
        ImGui::End();
        ImGui::Render();
    };

    // Frame 1: create node 101 (slot 0) and link 301 (slot 0), then select node 101
    // and simulate an active node drag interaction.
    run_editor_frame(true, false);
    ImNodes::SelectNode(101);
    editor->ClickInteraction.Type = ImNodesClickInteractionType_Node;
    REQUIRE(ImNodes::NumSelectedNodes() == 1);
    int sel_id = 0;
    ImNodes::GetSelectedNodes(&sel_id);
    CHECK(sel_id == 101);

    // Frame 2: drop node 101 and link 301 without calling ClearNodeSelection.
    run_editor_frame(false, false);
    CHECK(ImNodes::NumSelectedNodes() == 0);
    CHECK(editor->ClickInteraction.Type == ImNodesClickInteractionType_None);

    // Frame 3: submit node 103 and link 302, reusing freed slot 0; neither may be selected.
    run_editor_frame(false, true);
    CHECK(ImNodes::NumSelectedNodes() == 0);
    CHECK(ImNodes::NumSelectedLinks() == 0);
    CHECK_FALSE(ImNodes::IsNodeSelected(103));
    CHECK_FALSE(ImNodes::IsLinkSelected(302));

    // Also verify link selection and ClickInteractionType_Link cleanup on pool destruction.
    ImNodes::SelectLink(302);
    editor->ClickInteraction.Type = ImNodesClickInteractionType_Link;
    REQUIRE(ImNodes::NumSelectedLinks() == 1);
    run_editor_frame(false, false);
    CHECK(ImNodes::NumSelectedLinks() == 0);
    CHECK(editor->ClickInteraction.Type == ImNodesClickInteractionType_None);

    run_editor_frame(true, false);
    CHECK(ImNodes::NumSelectedLinks() == 0);
    CHECK_FALSE(ImNodes::IsLinkSelected(301));

    ImNodes::EditorContextFree(editor);
    ImNodes::DestroyContext(ctx);
    ImNodes::SetCurrentContext(nullptr);
}

TEST_CASE("node_editor: F1 merge patch reference rewire clears stale keys across all patch sites") {
    SessionGraphRig rig = open_session_rig("f1_ref_rewire", false, true);

    const std::string toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "F1 Merge Patch Reference Rewire"

[[state]]
id = "s_gain"
type = "number"
default = 1.5
min = 0.0
max = 5.0

[[state]]
id = "rng_a"
type = "range"
default = [0.0, 2.0]
min = 0.0
max = 10.0

[[state]]
id = "rng_b"
type = "range"
default = [1.0, 4.0]
min = 0.0
max = 10.0

[[state]]
id = "src_sel_a"
type = "text"
default = "s_tens"
choices = ["s_tens", "s_tens_b"]

[[state]]
id = "src_sel_b"
type = "text"
default = "s_tens_b"
choices = ["s_tens", "s_tens_b"]

[[control]]
id = "c_gain"
kind = "slider"
bind = "value"
options = { min = 0.0, max = 5.0, value = 1.0 }

[[control]]
id = "c_target"
kind = "slider"
bind = "value"
options = { min = { control = "c_gain", default = 0.0 }, max = 10.0, value = 2.0 }

[[control]]
id = "transport"
kind = "transport"
bind = "cursor"

[[source]]
id = "s_cat"
catalog = "table:run42_metrics"

[[source]]
id = "s_tens"
catalog = "tensor:attn/weights"
transform = [{ op = "slice", axis = 0, index = 0 }, { op = "slice", axis = 0, index = 0 }]

[[source]]
id = "s_tens_b"
catalog = "tensor:attn/weights"
transform = [{ op = "slice", axis = 0, index = 1 }, { op = "slice", axis = 0, index = 0 }]

[[program]]
id = "wgsl_p"
inputs = [{ var = "x", source = "live:a" }]
params = { gain = { control = "c_gain", default = 1.0 } }
output = { kind = "pixels", width = 16, height = 16 }
wgsl = """
struct Params { gain: f32 };
@group(0) @binding(0) var<storage, read> x: array<f32>;
@group(0) @binding(1) var<storage, read_write> pixels: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;
@compute @workgroup_size(1) fn run() { pixels[0] = u32(x[0] * params.gain); }
"""

[[panel]]
id = "txt"
primitive = "text"
options = { format = "v={v}", fields = { v = { control = "c_gain", default = 1.0 } } }

[[panel]]
id = "hm"
primitive = "heatmap"
bind = { values = { state = "src_sel_a", default = "s_tens" } }
options = { range = { state = "rng_a", default = [0.0, 2.0] } }

[[panel]]
id = "chart"
primitive = "series"
bind = { x = "s_cat.step", y = "s_cat.loss" }
options = { x_range = { state = "rng_a", default = [0.0, 2.0] } }

[[panel]]
id = "scene_p"
primitive = "scene"
bind = { scene = "live:scene" }

[layout]
split = "vertical"
children = [
  { split = "horizontal", children = ["txt", "hm", "chart", "scene_p"] },
  { split = "horizontal", children = ["c_gain", "c_target", "transport"] }
]
)toml";
    rig.load_toml(toml, "f1_rewire");

    // 1. program.params: control(+default) -> state:cursor(+field) -> plain state -> selection(+field) -> control
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:cursor", "value", "program:wgsl_p", "param:gain"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& pv = bp.find_program("wgsl_p")->params.at("gain");
        REQUIRE(blueprint::is_reference(pv));
        const auto& r = std::get<blueprint::Reference>(pv);
        CHECK(r.kind == blueprint::Reference::Kind::state);
        CHECK(r.target == "cursor");
        REQUIRE(r.field.has_value());
        CHECK(*r.field == "step");
        CHECK(r.fallback.is_null());
    }
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:s_gain", "value", "program:wgsl_p", "param:gain"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& r = std::get<blueprint::Reference>(bp.find_program("wgsl_p")->params.at("gain"));
        CHECK(r.kind == blueprint::Reference::Kind::state);
        CHECK(r.target == "s_gain");
        CHECK_FALSE(r.field.has_value());
        CHECK(r.fallback.is_null());
    }
    REQUIRE_MESSAGE(rig.pane->graph_connect("panel:scene_p", "pick", "program:wgsl_p", "param:gain"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& r = std::get<blueprint::Reference>(bp.find_program("wgsl_p")->params.at("gain"));
        CHECK(r.kind == blueprint::Reference::Kind::selection);
        CHECK(r.target == "scene_p");
        REQUIRE(r.field.has_value());
        CHECK(*r.field == "index");
    }
    REQUIRE_MESSAGE(rig.pane->graph_connect("control:c_gain", "value", "program:wgsl_p", "param:gain"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& r = std::get<blueprint::Reference>(bp.find_program("wgsl_p")->params.at("gain"));
        CHECK(r.kind == blueprint::Reference::Kind::control);
        CHECK(r.target == "c_gain");
        CHECK_FALSE(r.field.has_value());
    }

    // 2. panel.options.fields: control(+default) -> state:cursor(+field) -> plain state -> selection
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:cursor", "value", "panel:txt", "ref:text.v"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& fv = bp.find_panel("txt")->options.bound_text->fields.at("v");
        const auto& r = std::get<blueprint::Reference>(fv);
        CHECK(r.kind == blueprint::Reference::Kind::state);
        CHECK(r.target == "cursor");
        REQUIRE(r.field.has_value());
        CHECK(*r.field == "step");
        CHECK(r.fallback.is_null());
    }
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:s_gain", "value", "panel:txt", "ref:text.v"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& r = std::get<blueprint::Reference>(bp.find_panel("txt")->options.bound_text->fields.at("v"));
        CHECK(r.kind == blueprint::Reference::Kind::state);
        CHECK(r.target == "s_gain");
        CHECK_FALSE(r.field.has_value());
    }
    REQUIRE_MESSAGE(rig.pane->graph_connect("panel:scene_p", "pick", "panel:txt", "ref:text.v"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& r = std::get<blueprint::Reference>(bp.find_panel("txt")->options.bound_text->fields.at("v"));
        CHECK(r.kind == blueprint::Reference::Kind::selection);
        CHECK(r.target == "scene_p");
        REQUIRE(r.field.has_value());
        CHECK(*r.field == "index");
    }

    // 3. panel.options.range and x_range: state(+default) -> another state clears stale default
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:rng_b", "value", "panel:hm", "ref:range"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& r = bp.find_panel("hm")->options.references.at("range");
        CHECK(r.kind == blueprint::Reference::Kind::state);
        CHECK(r.target == "rng_b");
        CHECK(r.fallback.is_null());
    }
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:rng_b", "value", "panel:chart", "ref:x_range"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& r = bp.find_panel("chart")->options.references.at("x_range");
        CHECK(r.kind == blueprint::Reference::Kind::state);
        CHECK(r.target == "rng_b");
        CHECK(r.fallback.is_null());
    }

    // 4. panel.bind: state(+default) -> another state clears stale default
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:src_sel_b", "value", "panel:hm", "values"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& b = bp.find_panel("hm")->bind.at("values");
        REQUIRE(b.reference.has_value());
        CHECK(b.reference->kind == blueprint::Reference::Kind::state);
        CHECK(b.reference->target == "src_sel_b");
        CHECK(b.reference->fallback.is_null());
    }

    // 5. control.options.min: control(+default) -> state:cursor(+field) -> plain state
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:cursor", "value", "control:c_target", "ref:min"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& r = bp.find_control("c_target")->options.references.at("min");
        CHECK(r.kind == blueprint::Reference::Kind::state);
        CHECK(r.target == "cursor");
        REQUIRE(r.field.has_value());
        CHECK(*r.field == "first");
        CHECK(r.fallback.is_null());
    }
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:s_gain", "value", "control:c_target", "ref:min"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto& r = bp.find_control("c_target")->options.references.at("min");
        CHECK(r.kind == blueprint::Reference::Kind::state);
        CHECK(r.target == "s_gain");
        CHECK_FALSE(r.field.has_value());
    }
}

TEST_CASE("node_editor: F2 preserves Entity::x, Annotation::x, and Transform::x across wire edits") {
    SessionGraphRig rig = open_session_rig("f2_preserve_x", false, true);

    const std::string toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "F2 Extension Preservation"

[[state]]
id = "idx"
type = "integer"
default = 0
min = 0
max = 3

[[state]]
id = "thr_val"
type = "number"
default = 0.5

[[source]]
id = "s_cat"
catalog = "table:run42_metrics"

[[source]]
id = "s_alt"
catalog = "table:run42_metrics"

[[source]]
id = "s_tens"
catalog = "tensor:attn/weights"
[[source.transform]]
op = "slice"
axis = 0
index = 0
[source.transform.x]
vendor = "tr_keep"
tags = ["a", "b"]

[[panel]]
id = "chart"
primitive = "series"
bind = { x = "s_cat.step", y = "s_cat.loss" }
[[panel.annotation]]
id = "thr"
kind = "threshold"
axis = "y"
value = { state = "thr_val", default = 0.25 }
[panel.annotation.x]
vendor = "ann_thr_keep"
rank = 4
[[panel.annotation]]
id = "lbl"
kind = "label"
at = [1.0, 2.0]
text = "v={v}"
fields = { v = "s_cat.loss" }
[panel.annotation.x]
vendor = "ann_lbl_keep"
nested = { ok = true }

[[panel]]
id = "scene_a"
primitive = "scene"
bind = { scene = "live:scene" }
[[panel.entity]]
path = "cloud"
draw = "points"
bind = { positions = "s_tens" }
[panel.entity.x]
vendor = "ent_keep"
count = 7

[[panel]]
id = "scene_b"
primitive = "scene"
bind = { scene = "live:scene" }

[layout]
split = "horizontal"
children = ["chart", "scene_a", "scene_b"]
)toml";
    rig.load_toml(toml, "f2_x");

    const json want_tr_x = {{"vendor", "tr_keep"}, {"tags", {"a", "b"}}};
    const json want_ent_x = {{"vendor", "ent_keep"}, {"count", 7}};
    const json want_ann_thr_x = {{"vendor", "ann_thr_keep"}, {"rank", 4}};
    const json want_ann_lbl_x = {{"vendor", "ann_lbl_keep"}, {"nested", {{"ok", true}}}};

    // 1. Transform::x survives reference connect and disconnect (via blueprint.set_text fallback).
    REQUIRE_MESSAGE(rig.pane->graph_connect("state:idx", "value", "source:s_tens", "step[0].index"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_source("s_tens")->transforms[0].references.count("index") == 1);
    CHECK(rig.current_bp().find_source("s_tens")->transforms[0].x == want_tr_x);
    REQUIRE_MESSAGE(rig.pane->graph_disconnect("state:idx", "value", "source:s_tens", "step[0].index"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_source("s_tens")->transforms[0].references.empty());
    CHECK(rig.current_bp().find_source("s_tens")->transforms[0].x == want_tr_x);
    REQUIRE(rig.pane->undo());
    CHECK(rig.current_bp().find_source("s_tens")->transforms[0].x == want_tr_x);

    // 2. Entity::x survives slot connect, reference connect, and moving to another scene panel.
    REQUIRE_MESSAGE(rig.pane->graph_connect("source:s_tens", "out", "entity:scene_a/cloud", "values"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_panel("scene_a")->entities[0].x == want_ent_x);
    REQUIRE_MESSAGE(rig.pane->graph_connect("panel:scene_a", "pick", "entity:scene_a/cloud", "ref:highlight"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_panel("scene_a")->entities[0].x == want_ent_x);
    REQUIRE_MESSAGE(rig.pane->graph_connect("entity:scene_a/cloud", "scene", "panel:scene_b", "entities"),
                    rig.pane->error().message);
    REQUIRE(rig.current_bp().find_panel("scene_b")->entities.size() == 1);
    CHECK(rig.current_bp().find_panel("scene_b")->entities[0].x == want_ent_x);

    // 3. Annotation::x survives reference disconnect and text-field source rewire.
    REQUIRE_MESSAGE(rig.pane->graph_disconnect("state:thr_val", "value", "panel:chart", "ref:ann.thr.value"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_panel("chart")->annotations[0].value == 0.25);
    CHECK(rig.current_bp().find_panel("chart")->annotations[0].x == want_ann_thr_x);

    REQUIRE_MESSAGE(rig.pane->graph_connect("source:s_alt", "out", "panel:chart", "ann.lbl.text.v"),
                    rig.pane->error().message);
    CHECK(std::get<std::string>(rig.current_bp().find_panel("chart")->annotations[1].text->fields.at("v")) == "s_alt");
    CHECK(rig.current_bp().find_panel("chart")->annotations[1].x == want_ann_lbl_x);
}

TEST_CASE("node_editor: F3 annotation wires, piece ui/draw resources, and multi-segment entity paths") {
    SessionGraphRig rig = open_session_rig("f3_ann_piece_entity", false, true);

    const std::string pieces_toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "F3 Edge Cases"

[[piece]]
name = "scene_pub_ui"
version = 1
description = "Scene draw piece publishing a buffer named ui"
[[piece.resources]]
id = "ui"
kind = "buffer"
element = "vec4<f32>"
count = 16
publish = true
[piece.derive]
passes = [{ entry = "run", workgroups = [1, 1, 1], writes = ["ui"] }]
[piece.draw]
passes = [{ kind = "render", fragment = "fs" }]
[piece.files]
derive = "@compute @workgroup_size(1) fn run() {}"
draw = "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }"

[[piece]]
name = "ui_pub_draw"
version = 1
description = "UI piece publishing a buffer named draw"
[[piece.resources]]
id = "draw"
kind = "buffer"
element = "vec4<f32>"
count = 16
publish = true
[piece.derive]
passes = [{ entry = "run", workgroups = [1, 1, 1], writes = ["draw"] }]
[piece.ui]
frame_ms = 4.0
[piece.files]
derive = "@compute @workgroup_size(1) fn run() {}"
ui = "local function draw(ctx) ui.text('ok') end\nreturn { draw = draw }\n"

[[piece]]
name = "buf_reader"
version = 1
description = "Consumes a vec4<f32> buffer"
[[piece.inputs]]
name = "buf_in"
kind = "buffer"
element = "vec4<f32>"
optional = true
[piece.draw]
passes = [{ kind = "render", fragment = "fs" }]
[piece.files]
draw = "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }"
)toml";

    auto parsed = blueprint::parse_toml(pieces_toml);
    REQUIRE(parsed.ok());
    const std::string h_scene_ui = cb::programs::piece_hash(parsed.blueprint.pieces[0]);
    const std::string h_ui_draw = cb::programs::piece_hash(parsed.blueprint.pieces[1]);
    const std::string h_reader = cb::programs::piece_hash(parsed.blueprint.pieces[2]);

    const std::string toml = pieces_toml + R"toml(
[[state]]
id = "s_lo"
type = "number"
default = 2.0

[[state]]
id = "s_hi"
type = "number"
default = 8.0

[[source]]
id = "s_cat"
catalog = "table:run42_metrics"

[[source]]
id = "s_alt"
catalog = "table:run42_metrics"

[[source]]
id = "s_tens"
catalog = "tensor:attn/weights"

[[program]]
id = "scene_prod"
piece = { name = "scene_pub_ui", version = 1, from = "inline", hash = ")toml" + h_scene_ui + R"toml(" }
panel = "scene_a"

[[program]]
id = "ui_prod"
piece = { name = "ui_pub_draw", version = 1, from = "inline", hash = ")toml" + h_ui_draw + R"toml(" }
panel = "ui_p"

[[program]]
id = "cons"
piece = { name = "buf_reader", version = 1, from = "inline", hash = ")toml" + h_reader + R"toml(" }
panel = "scene_a"

[[panel]]
id = "chart"
primitive = "series"
bind = { x = "s_cat.step", y = "s_cat.loss" }
[[panel.annotation]]
id = "band_fb"
kind = "band"
axis = "y"
range = [{ state = "s_lo", default = 2.0 }, 5.0]
[[panel.annotation]]
id = "band_hi"
kind = "band"
axis = "y"
range = [5.0, { state = "s_hi" }]
[[panel.annotation]]
id = "band_lo"
kind = "band"
axis = "y"
range = [{ state = "s_lo" }, -5.0]
[[panel.annotation]]
id = "lbl"
kind = "label"
at = [1.0, 2.0]
text = "label"
fields = { extra = "s_cat.loss" }

[[panel]]
id = "scene_a"
primitive = "scene"
bind = { scene = "live:scene" }
[[panel.annotation]]
id = "m_plain"
kind = "marker"
at = { selection = "scene_a" }
[[panel.annotation]]
id = "m_fb"
kind = "marker"
at = { selection = "scene_a", default = [1.0, 2.0, 3.0] }
[[panel.entity]]
path = "model/cloud"
draw = "points"
bind = { positions = "s_tens" }
[[panel.entity]]
path = "0/pts"
draw = "points"
bind = { positions = "s_tens" }

[[panel]]
id = "scene_b"
primitive = "scene"
bind = { scene = "live:scene" }
[[panel.entity]]
path = "existing/dup"
draw = "points"
bind = { positions = "s_tens" }

[[panel]]
id = "ui_p"
primitive = "ui"

[layout]
split = "horizontal"
children = ["chart", "scene_a", "scene_b", "ui_p"]
)toml";
    rig.load_toml(toml, "f3_cases");

    // 1. ref:ann.<aid>.at disconnect on scene panel writes [0,0,0] or valid fallback [1,2,3].
    REQUIRE_MESSAGE(rig.pane->graph_disconnect("panel:scene_a", "pick", "panel:scene_a", "ref:ann.m_plain.at"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_panel("scene_a")->annotations[0].at == json::array({0.0, 0.0, 0.0}));

    REQUIRE_MESSAGE(rig.pane->graph_disconnect("panel:scene_a", "pick", "panel:scene_a", "ref:ann.m_fb.at"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_panel("scene_a")->annotations[1].at == json::array({1.0, 2.0, 3.0}));

    // 2. ref:ann.<aid>.range[0] / range[1] preserve fallback and lo <= hi ordering.
    REQUIRE_MESSAGE(rig.pane->graph_disconnect("state:s_lo", "value", "panel:chart", "ref:ann.band_fb.range[0]"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_panel("chart")->annotations[0].range == json::array({2.0, 5.0}));

    REQUIRE_MESSAGE(rig.pane->graph_disconnect("state:s_hi", "value", "panel:chart", "ref:ann.band_hi.range[1]"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const json& rng = bp.find_panel("chart")->annotations[1].range;
        REQUIRE(rng.is_array());
        REQUIRE(rng.size() == 2);
        CHECK(rng[0].get<double>() == 5.0);
        CHECK(rng[1].get<double>() >= 5.0);
    }

    REQUIRE_MESSAGE(rig.pane->graph_disconnect("state:s_lo", "value", "panel:chart", "ref:ann.band_lo.range[0]"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const json& rng = bp.find_panel("chart")->annotations[2].range;
        REQUIRE(rng.is_array());
        REQUIRE(rng.size() == 2);
        CHECK(rng[0].get<double>() <= -5.0);
        CHECK(rng[1].get<double>() == -5.0);
    }

    // 3. ann.<aid>.text.<fname> source field connect and disconnect.
    REQUIRE_MESSAGE(rig.pane->graph_connect("source:s_alt", "out", "panel:chart", "ann.lbl.text.extra"),
                    rig.pane->error().message);
    CHECK(std::get<std::string>(rig.current_bp().find_panel("chart")->annotations[3].text->fields.at("extra")) ==
          "s_alt");
    REQUIRE_MESSAGE(rig.pane->graph_disconnect("source:s_alt", "out", "panel:chart", "ann.lbl.text.extra"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_panel("chart")->annotations[3].text->fields.count("extra") == 0);

    // 4. Published piece resources named "ui" and "draw" work as piece inputs and do NOT alias panel outputs.
    REQUIRE_MESSAGE(rig.pane->graph_connect("program:scene_prod", "ui", "program:cons", "buf_in"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_program("cons")->bind.at("buf_in") == "program:scene_prod/ui");

    REQUIRE_MESSAGE(rig.pane->graph_connect("program:ui_prod", "draw", "program:cons", "buf_in"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_program("cons")->bind.at("buf_in") == "program:ui_prod/draw");

    CHECK_FALSE(rig.pane->graph_connect("program:scene_prod", "ui", "panel:scene_b", "program"));
    CHECK(rig.pane->error().code == "program.bad_target");
    CHECK_FALSE(rig.pane->graph_connect("program:ui_prod", "draw", "panel:scene_b", "program"));
    CHECK(rig.pane->error().code == "program.bad_target");
    REQUIRE_MESSAGE(rig.pane->graph_connect("program:scene_prod", "draw", "panel:scene_b", "program"),
                    rig.pane->error().message);
    CHECK(*rig.current_bp().find_program("scene_prod")->panel == "scene_b");

    // 5. Multi-segment and digit-leading entity paths survive panel move unchanged (and suffix on collision).
    REQUIRE_MESSAGE(rig.pane->graph_connect("entity:scene_a/model/cloud", "scene", "panel:scene_b", "entities"),
                    rig.pane->error().message);
    REQUIRE_MESSAGE(rig.pane->graph_connect("entity:scene_a/0/pts", "scene", "panel:scene_b", "entities"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto* sb = bp.find_panel("scene_b");
        REQUIRE(sb != nullptr);
        std::set<std::string> paths;
        for (const auto& e : sb->entities) paths.insert(e.path);
        CHECK(paths.count("model/cloud") == 1);
        CHECK(paths.count("0/pts") == 1);
    }

    // Colliding path on destination appends _2 while keeping slash segments intact.
    const auto r_dup = rig.invoke(
        "entity.set",
        {{"panel", "scene_a"}, {"entity", {{"path", "existing/dup"}, {"draw", "points"}, {"bind", {{"positions", "s_tens"}}}}}});
    REQUIRE_MESSAGE(r_dup.ok, r_dup.error.message);
    rig.pane->update();
    REQUIRE_MESSAGE(rig.pane->graph_connect("entity:scene_a/existing/dup", "scene", "panel:scene_b", "entities"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto* sb = bp.find_panel("scene_b");
        bool has_orig = false, has_suffixed = false;
        for (const auto& e : sb->entities) {
            if (e.path == "existing/dup") has_orig = true;
            if (e.path == "existing/dup_2") has_suffixed = true;
        }
        CHECK(has_orig);
        CHECK(has_suffixed);
    }
}

TEST_CASE("node_editor: F4 UI +bind avoids reserved keys and rows for both source columns and state references") {
    SessionGraphRig rig = open_session_rig("f4_ui_bind_reserved", false, true);

    const std::string toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "F4 UI Bind Reserved Keys"

[[source]]
id = "s_tbl"
sql = "SELECT 1 AS rows, 2 AS val"

[[source]]
id = "s_cat"
catalog = "table:run42_metrics"

[[state]]
id = "scene"
type = "text"
default = "s_cat"
choices = ["s_cat"]

[[state]]
id = "rows"
type = "text"
default = "s_cat"
choices = ["s_cat"]

[[state]]
id = "program"
type = "text"
default = "s_cat"
choices = ["s_cat"]

[[state]]
id = "pick"
type = "text"
default = "s_cat"
choices = ["s_cat"]

[[state]]
id = "entities"
type = "text"
default = "s_cat"
choices = ["s_cat"]

[[panel]]
id = "chart"
primitive = "series"
bind = { y = "s_tbl.rows" }

[[panel]]
id = "ui_p"
primitive = "ui"

[layout]
split = "horizontal"
children = ["chart", "ui_p"]
)toml";
    rig.load_toml(toml, "f4_ui");

    // Wiring column `.rows` into UI `+bind` must NOT use the reserved `rows` slot (whose schema forbids dots).
    REQUIRE_MESSAGE(rig.pane->graph_connect("source:s_tbl", ".rows", "panel:ui_p", "+bind"),
                    rig.pane->error().message);
    {
        const auto bp = rig.current_bp();
        const auto* ui = bp.find_panel("ui_p");
        REQUIRE(ui != nullptr);
        CHECK(ui->bind.count("rows") == 0);
        REQUIRE(ui->bind.count("data_rows") == 1);
        CHECK(ui->bind.at("data_rows").bindings.front() == "s_tbl.rows");
    }

    // Wiring Reference states named scene/rows/program/pick/entities into UI `+bind` allocates safe slots.
    for (const char* st : {"scene", "rows", "program", "pick", "entities"}) {
        CAPTURE(st);
        REQUIRE_MESSAGE(rig.pane->graph_connect(std::string("state:") + st, "value", "panel:ui_p", "+bind"),
                        rig.pane->error().message);
    }
    const auto bp_after = rig.current_bp();
    const auto* ui = bp_after.find_panel("ui_p");
    REQUIRE(ui != nullptr);
    CHECK(ui->bind.count("scene") == 0);
    CHECK(ui->bind.count("rows") == 0);
    CHECK(ui->bind.count("program") == 0);
    CHECK(ui->bind.count("pick") == 0);
    CHECK(ui->bind.count("entities") == 0);
    CHECK(ui->bind.size() == 6);
    CHECK(blueprint::validate(caliper_ui::luau_checks(), bp_after).ok());
}

TEST_CASE("node_editor: F6 topological multi-node delete, error codes, reversed pin swap, and piece precheck") {
    SessionGraphRig rig = open_session_rig("f6_delete_and_cleanups", false, true);

    const std::string pieces_toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "F6 Topological Delete And Cleanups"

[[piece]]
name = "prod_piece"
version = 1
description = "Publishes buffer buf"
[[piece.resources]]
id = "buf"
kind = "buffer"
element = "vec4<f32>"
count = 16
publish = true
[piece.derive]
passes = [{ entry = "run", workgroups = [1, 1, 1], writes = ["buf"] }]
[piece.files]
derive = "@compute @workgroup_size(1) fn run() {}"

[[piece]]
name = "cons_piece"
version = 1
description = "Scene draw piece with input also named draw"
[[piece.inputs]]
name = "draw"
kind = "buffer"
element = "vec4<f32>"
optional = true
[piece.draw]
passes = [{ kind = "render", fragment = "fs" }]
[piece.files]
draw = "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }"

[[piece]]
name = "ui_needs_buf"
version = 1
description = "UI piece with required f32 buffer input"
[[piece.inputs]]
name = "b_req"
kind = "buffer"
element = "f32"
[piece.draw]
passes = [{ kind = "render", fragment = "fs" }]
[piece.ui]
frame_ms = 4.0
[piece.files]
draw = "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }"
ui = "local function draw(ctx) ui.text('ok') end\nreturn { draw = draw }\n"
)toml";

    auto parsed = blueprint::parse_toml(pieces_toml);
    REQUIRE(parsed.ok());
    const std::string h_prod = cb::programs::piece_hash(parsed.blueprint.pieces[0]);
    const std::string h_cons = cb::programs::piece_hash(parsed.blueprint.pieces[1]);

    // Note declaration orders intentionally put dependents BEFORE providers:
    // - source:child declared BEFORE source:parent
    // - program:cons declared BEFORE program:prod
    // - control:c_dep declared BEFORE control:c_prov
    // - source:s_ref_ctl reads control:c_dep and panel:p_pick via transform references
    const std::string toml = pieces_toml + R"toml(
[[control]]
id = "c_dep"
kind = "slider"
bind = "value"
options = { min = { control = "c_prov" }, max = 10.0, value = 2.0 }

[[control]]
id = "c_prov"
kind = "slider"
bind = "value"
options = { min = 0.0, max = 5.0, value = 1.0 }

[[source]]
id = "child"
from = "parent"

[[source]]
id = "parent"
catalog = "table:run42_metrics"

[[source]]
id = "s_ref_ctl"
catalog = "tensor:attn/weights"
transform = [{ op = "slice", axis = 0, index = { control = "c_dep" } }, { op = "slice", axis = 0, index = { selection = "p_pick", field = "index" } }]

[[program]]
id = "cons"
piece = { name = "cons_piece", version = 1, from = "inline", hash = ")toml" + h_cons + R"toml(" }
bind = { draw = "program:prod/buf" }
panel = "p_pick"

[[program]]
id = "prod"
piece = { name = "prod_piece", version = 1, from = "inline", hash = ")toml" + h_prod + R"toml(" }

[[program]]
id = "wgsl_p"
inputs = [{ var = "x", source = "live:a" }]
output = { kind = "pixels", width = 16, height = 16 }
wgsl = """
@group(0) @binding(0) var<storage, read> x: array<f32>;
@group(0) @binding(1) var<storage, read_write> pixels: array<u32>;
@compute @workgroup_size(1) fn run() { pixels[0] = u32(x[0]); }
"""

[[panel]]
id = "p_pick"
primitive = "scene"
bind = { scene = "live:scene" }

[[panel]]
id = "keep_txt"
primitive = "text"
options = { text = "Keep" }

[layout]
split = "vertical"
children = [
  { split = "horizontal", children = ["p_pick", "keep_txt"] },
  { split = "horizontal", children = ["c_dep", "c_prov"] }
]
)toml";
    rig.load_toml(toml, "f6_test");

    // 1. Reversed pin swap works even when destination node has both an input and output named "draw".
    REQUIRE_MESSAGE(rig.pane->graph_disconnect("program:prod", "buf", "program:cons", "draw"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_program("cons")->bind.count("draw") == 0);
    // Pass reversed (input_node, "draw", output_node, "buf") — cons has BOTH input "draw" and output "draw",
    // while prod has ONLY output "buf"!
    REQUIRE_MESSAGE(rig.pane->graph_connect("program:cons", "draw", "program:prod", "buf"),
                    rig.pane->error().message);
    CHECK(rig.current_bp().find_program("cons")->bind.at("draw") == "program:prod/buf");

    // 2. Invalid standalone WGSL input refuses with blueprint.bad_binding (not program.over_limits).
    CHECK_FALSE(rig.pane->graph_connect("source:parent", "out", "program:wgsl_p", "x"));
    CHECK(rig.pane->error().code == "blueprint.bad_binding");

    // 3. Adding a UI piece with an unbound required buffer input refuses BEFORE creating any UI panel
    //    and leaves the Redo stack clean!
    const size_t panels_before = rig.current_bp().panels.size();
    const size_t redo_before = rig.redo_steps();
    CHECK_FALSE(rig.pane->graph_add_node({NodeAddRequest::Kind::piece, "inline/ui_needs_buf@1", {}}));
    CHECK(rig.pane->error().code == "piece.bad_binding");
    CHECK(rig.current_bp().panels.size() == panels_before);
    CHECK(rig.redo_steps() == redo_before);

    // 4. Topological multi-node delete succeeds when child source, consumer piece, dependent control,
    //    and transform-referencing source are all selected together in provider-first order!
    REQUIRE_MESSAGE(
        rig.pane->graph_delete_nodes(
            {"source:parent", "source:child", "program:prod", "program:cons", "control:c_prov", "control:c_dep",
             "panel:p_pick", "source:s_ref_ctl"}),
        rig.pane->error().message);
    const auto after = rig.current_bp();
    CHECK(after.find_source("parent") == nullptr);
    CHECK(after.find_source("child") == nullptr);
    CHECK(after.find_source("s_ref_ctl") == nullptr);
    CHECK(after.find_program("prod") == nullptr);
    CHECK(after.find_program("cons") == nullptr);
    CHECK(after.find_control("c_prov") == nullptr);
    CHECK(after.find_control("c_dep") == nullptr);
    CHECK(after.find_panel("p_pick") == nullptr);
    CHECK(after.find_panel("keep_txt") != nullptr);
    CHECK(blueprint::validate(caliper_ui::luau_checks(), after).ok());
}

TEST_CASE("builder-draft-reply") {
    struct Deferred : ReadOnlyMemoryPort {
        using ReadOnlyMemoryPort::ReadOnlyMemoryPort;
        std::vector<cb::CommandInvocation> sent;
        std::promise<cb::CommandResult> reply;
        std::future<cb::CommandResult> submit_edits(std::vector<cb::CommandInvocation> edits) override {
            sent = std::move(edits);
            reply = {};
            return reply.get_future();
        }
    };
    const auto initial = blueprint::parse_toml("caliper_blueprint = 4\n");
    REQUIRE(initial.ok());
    auto port = std::make_unique<Deferred>(initial.blueprint);
    auto& pending = *port;
    BuilderPane pane(std::move(port));
    auto titled = initial.blueprint;
    titled.instrument.title = "First";
    const auto first = blueprint::to_toml(titled);
    titled.instrument.title = "Second";
    const auto second = blueprint::to_toml(titled);

    REQUIRE(pane.set_draft(first));
    REQUIRE(pending.sent.size() == 1);
    REQUIRE(pending.sent.front().args.at("text") == first);
    REQUIRE_FALSE(pane.set_draft(second));
    REQUIRE(pane.error().code == "command.busy");
    REQUIRE(pane.diagnostics().empty());
    REQUIRE(pane.text() == second);
    const auto applied = blueprint::parse_toml(pending.sent.front().args.at("text").get<std::string>());
    REQUIRE(applied.ok());
    pending.set_blueprint(applied.blueprint, "test");
    pending.reply.set_value(cb::CommandResult::success({}, json::object()));
    pane.update();
    REQUIRE(pane.open_blueprint()->text == first);
    CHECK(pane.text().find("Second") != std::string::npos);
    CHECK_FALSE(pane.text() == first);
}

namespace {

constexpr char kFlagNode[] = "graph:node:state:flag";

struct DeferredGraphPort : ReadOnlyMemoryPort {
    using ReadOnlyMemoryPort::ReadOnlyMemoryPort;
    std::vector<cb::CommandInvocation> sent;
    std::promise<cb::CommandResult> reply;

    std::future<cb::CommandResult> submit_edits(std::vector<cb::CommandInvocation> edits) override {
        REQUIRE(edits.size() == 1);
        sent.push_back(std::move(edits.front()));
        reply = {};
        return reply.get_future();
    }
};

struct DeferredGraph {
    HeadlessImGui ui;
    BuilderPane pane;
    DeferredGraphPort& pending;
    BlueprintRect before;
    std::string original;

    static std::unique_ptr<DeferredGraphPort> make_port() {
        blueprint::Blueprint bp;
        blueprint::StateVar flag;
        flag.id = "flag";
        flag.type = blueprint::StateType::boolean;
        flag.default_value = false;
        bp.states.push_back(std::move(flag));
        return std::make_unique<DeferredGraphPort>(std::move(bp));
    }

    DeferredGraph() : pane(make_port(), {{}, {}, {}, true}), pending(static_cast<DeferredGraphPort&>(pane.port())) {
        pane.set_build_mode(true);
        pane.set_graph_mode(true);
        ui.draw_frame(pane);
        original = pane.text();
        REQUIRE(pane.item_rect(kFlagNode, &before));
    }

    void select_flag() {
        ui.click_point(pane, before.x + before.w * 0.5f, before.y + 12.0f);
        REQUIRE(pane.selected_graph_node() == "state:flag");
    }

    void refuse_edit() {
        REQUIRE(pending.sent.size() == 1);
        pending.reply.set_value(cb::CommandResult::failure(pending.sent.front().id,
                                                           cb::Error("test.readonly", "The port refused the edit.")));
        pane.update();
        ui.draw_frame(pane);
        CHECK(pane.error().code == "test.readonly");
        CHECK(pane.text() == original);
    }
};

}  // namespace

TEST_CASE_FIXTURE(DeferredGraph, "node_editor: a delayed move refusal restores both coordinates") {
    // Drag the title bar in both directions before the mouse release.
    const float x = before.x + before.w * 0.5f;
    const float y = before.y + 12.0f;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    ui.draw_frame(pane);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    ui.draw_frame(pane);
    io.AddMousePosEvent(x + 80.0f, y + 50.0f);
    ui.draw_frame(pane);
    REQUIRE(pending.sent.empty());
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    ui.draw_frame(pane);
    REQUIRE(pending.sent.size() == 1);
    REQUIRE(pending.sent.front().name == "blueprint.set_text");

    ui.draw_frame(pane);
    BlueprintRect preview;
    REQUIRE(pane.item_rect(kFlagNode, &preview));
    REQUIRE(preview.x != before.x);
    REQUIRE(preview.y != before.y);
    refuse_edit();

    BlueprintRect after;
    REQUIRE(pane.item_rect(kFlagNode, &after));
    CHECK(after.x == before.x);
    CHECK(after.y == before.y);
}

TEST_CASE_FIXTURE(DeferredGraph, "node_editor: a delayed Delete refusal keeps the selection available to Delete") {
    select_flag();
    const auto press_delete = [&] {
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, true);
        ui.draw_frame(pane, true);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Delete, false);
        ui.draw_frame(pane, true);
    };
    press_delete();
    refuse_edit();
    CHECK(pane.selected_graph_node() == "state:flag");

    // Delete uses the selection snapshot from the graph draw.
    press_delete();
    REQUIRE(pending.sent.size() == 2);
    CHECK(pending.sent.back().name == "state.remove");
    CHECK(pending.sent.back().args.at("id") == "flag");
}

TEST_CASE_FIXTURE(DeferredGraph, "node_editor: a refused add never selects a later state with the same ID") {
    select_flag();
    REQUIRE(pane.graph_add_node({NodeAddRequest::Kind::state, "number", {}}));
    refuse_edit();
    REQUIRE(pending.sent.front().args.at("id") == "number");
    CHECK(pane.selected_graph_node() == "state:flag");

    // Another editor publishes the same ID in this document.
    const auto& open = pane.open_blueprint();
    REQUIRE(open.has_value());
    auto updated = open->blueprint;
    blueprint::StateVar number;
    number.id = "number";
    number.type = blueprint::StateType::number;
    number.default_value = 0.0;
    updated.states.push_back(std::move(number));
    pending.set_blueprint(std::move(updated), open->id.value());
    ui.draw_frame(pane);
    REQUIRE(pane.item_rect("graph:node:state:number", nullptr));
    CHECK(pane.selected_graph_node() == "state:flag");
}
