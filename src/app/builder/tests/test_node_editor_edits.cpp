// Node Editor History, Input, and Queue
#include "support/builder/node_editor_case_fixtures.h"

#include "app/builder/builder_pane.h"
#include "app/builder/node_editor_edit.h"
#include "app/builder/node_editor_layout.h"
#include "app/builder/node_editor_model.h"
#include "runtime/blueprint_runtime/blueprint_layout.h"
#include "runtime/interface_engine/luau_checks.h"

#include <compute/programs/pieces.h>
#include <core/blueprint/format.h>
#include <core/blueprint/validate.h>
#include <core/catalog/catalog.h>
#include <core/commands/command.h>
#include <core/commands/queue.h>
#include <core/session/session.h>
#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace caliper_host;
namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;
using caliper_test::node_editor::HeadlessImGui;
using caliper_test::node_editor::SessionGraphRig;
using caliper_test::node_editor::fixture_path;
using caliper_test::node_editor::mnist_path;
using caliper_test::node_editor::open_session_rig;
using caliper_test::node_editor::parse_file;

namespace {

// Verifies Blueprint v4 `$defs/extension` rules recursively: no nulls, finite numbers.
void check_extension_schema(const json& v, const std::string& path = "x") {
    INFO("extension path: " << path);
    CHECK_FALSE(v.is_null());
    if (v.is_number_float()) {
        CHECK(std::isfinite(v.get<double>()));
    } else if (v.is_array()) {
        for (size_t i = 0; i < v.size(); ++i) {
            check_extension_schema(v[i], path + "[" + std::to_string(i) + "]");
        }
    } else if (v.is_object()) {
        for (const auto& [k, child] : v.items()) {
            check_extension_schema(child, path + "." + k);
        }
    }
}

void check_node_editor_ext_valid(const json& x) {
    REQUIRE(x.is_object());
    check_extension_schema(x);
    REQUIRE(x.contains("node_editor"));
    const json& ne = x["node_editor"];
    REQUIRE(ne.is_object());
    CHECK(ne.value("version", 0) == 1);
    REQUIRE(ne.contains("pos"));
    REQUIRE(ne["pos"].is_object());
    for (const auto& item : ne["pos"].items()) {
        const std::string& pos_key = item.key();
        const json& arr = item.value();
        INFO("pos key: " << pos_key);
        REQUIRE(arr.is_array());
        REQUIRE(arr.size() == 2);
        const double px = arr[0].get<double>();
        const double py = arr[1].get<double>();
        CHECK(std::isfinite(px));
        CHECK(std::isfinite(py));
        CHECK(px >= -1.0e6);
        CHECK(px <= 1.0e6);
        CHECK(py >= -1.0e6);
        CHECK(py <= 1.0e6);
    }
}

void drag_mouse(HeadlessImGui& ui, BuilderPane& pane, float x0, float y0, float x1, float y1, int steps = 12) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(x0, y0);
    ui.draw_frame(pane);
    io.AddMouseButtonEvent(0, true);
    ui.draw_frame(pane);
    for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        io.AddMousePosEvent(std::round(x0 + (x1 - x0) * t), std::round(y0 + (y1 - y0) * t));
        ui.draw_frame(pane);
    }
    io.AddMouseButtonEvent(0, false);
    ui.draw_frame(pane);
    ui.draw_frame(pane);
}

void press_key(HeadlessImGui& ui, BuilderPane& pane, ImGuiKey key, ImGuiKeyChord mods = 0) {
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiKey cmd = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
    if (mods & ImGuiMod_Ctrl) io.AddKeyEvent(cmd, true);
    if (mods & ImGuiMod_Shift) io.AddKeyEvent(ImGuiMod_Shift, true);
    io.AddKeyEvent(key, true);
    ui.draw_frame(pane, true);
    io.AddKeyEvent(key, false);
    if (mods & ImGuiMod_Shift) io.AddKeyEvent(ImGuiMod_Shift, false);
    if (mods & ImGuiMod_Ctrl) io.AddKeyEvent(cmd, false);
    ui.draw_frame(pane, true);
    ui.draw_frame(pane);
}

// One source, one panel and a free state for the cases that use the mouse on the graph.
constexpr char kMouseBlueprint[] = R"toml(
caliper_blueprint = 4

[instrument]
title = "Mouse Interaction Blueprint"

[[state]]
id = "unused_flag"
title = "Unused Flag"
type = "boolean"
default = false

[[source]]
id = "metrics"
catalog = "table:run42_metrics"

[[panel]]
id = "chart"
primitive = "series"
title = "Metrics Chart"
bind = { y = "metrics.loss" }

[layout]
panel = "chart"
)toml";

}  // namespace

TEST_CASE("node_editor: lossless round-trip across all 5 MNIST blueprints and all 7 fixtures with Undo, Redo, and Auto Layout") {
    struct Entry {
        std::string name;
        std::string path;
        bool mnist;
    };
    const std::vector<Entry> all_blueprints = {
        {"mnist_class_separation", mnist_path("class_separation"), true},
        {"mnist_decision_boundary", mnist_path("decision_boundary"), true},
        {"mnist_digit_occlusion", mnist_path("digit_occlusion"), true},
        {"mnist_spatial_robustness", mnist_path("spatial_robustness"), true},
        {"mnist_stroke_evidence", mnist_path("stroke_evidence"), true},
        {"fixture_attention_entropy", fixture_path("attention-entropy.blueprint.toml"), false},
        {"fixture_dashboard", fixture_path("dashboard.blueprint.toml"), false},
        {"fixture_every_primitive", fixture_path("every-primitive.blueprint.toml"), false},
        {"fixture_instruments", fixture_path("instruments.blueprint.toml"), false},
        {"fixture_minimal", fixture_path("minimal.blueprint.toml"), false},
        {"fixture_programs", fixture_path("programs.blueprint.toml"), false},
        {"fixture_ui_piece", fixture_path("piece-interface.blueprint.toml"), false},
    };

    const json custom_ext = {{"vendor", "step2_roundtrip"}, {"flags", {1, 2, 3}}, {"nested", {{"ok", true}}}};

    for (const auto& entry : all_blueprints) {
        CAPTURE(entry.name);
        blueprint::Blueprint original = parse_file(entry.path);
        json root_x = original.x.is_object() ? original.x : json::object();
        root_x["custom_ext"] = custom_ext;
        original.x = root_x;

        const std::string pre_toml = blueprint::to_toml(original);
        const auto pre_reparsed = blueprint::parse_toml(pre_toml);
        REQUIRE(pre_reparsed.ok());

        SessionGraphRig rig = open_session_rig("rt_" + entry.name, entry.mnist, false);
        rig.load_toml(pre_toml);

        const blueprint::Blueprint pre_bp = rig.current_bp();
        const std::string pre_session_toml = rig.current_toml();
        const size_t steps_before = rig.undo_steps();

        // Project graph and simulate dragging up to 3 nodes in one multi-node gesture.
        // (`minimal.blueprint.toml` intentionally has 0 nodes, so use a synthetic saved key there.)
        const NodeGraphModel g = build_node_graph(pre_bp);
        const NodeGraphLayout lay = compute_node_graph_layout(g, pre_bp.x);

        std::map<std::string, std::pair<double, double>> moved;
        if (!g.nodes.empty()) {
            const size_t move_count = std::min<size_t>(3, g.nodes.size());
            for (size_t i = 0; i < move_count; ++i) {
                const NodePlacement& pl = lay.placements[i];
                moved[g.nodes[i].key] = {static_cast<double>(pl.x) + 123.45, static_cast<double>(pl.y) - 42.75};
            }
        } else {
            moved["panel:empty_placeholder"] = {123.45, -42.75};
        }

        REQUIRE_MESSAGE(rig.pane->graph_commit_positions(moved), rig.pane->error().message);
        // Multi-node drag must coalesce into exactly ONE undo step.
        CHECK(rig.undo_steps() == steps_before + 1);

        const blueprint::Blueprint moved_bp = rig.current_bp();
        const std::string moved_toml = rig.current_toml();

        // Validate schema rules on Blueprint::x and preserve custom sibling extension.
        check_node_editor_ext_valid(moved_bp.x);
        REQUIRE(moved_bp.x.contains("custom_ext"));
        CHECK(moved_bp.x["custom_ext"] == custom_ext);

        // Serialize -> re-parse -> validate -> assert full semantic Blueprint equality.
        const auto reparsed = blueprint::parse_toml(moved_toml);
        std::string parse_diags;
        for (const auto& d : reparsed.diagnostics) parse_diags += d.code + ": " + d.message + "\n";
        REQUIRE_MESSAGE(reparsed.ok(), parse_diags);
        const auto val = blueprint::validate(caliper_ui::luau_checks(), reparsed.blueprint);
        std::string val_diags;
        for (const auto& d : val.diagnostics)
            if (d.severity == blueprint::Severity::error) val_diags += d.code + ": " + d.message + "\n";
        CHECK_MESSAGE(val.ok(), val_diags);
        CHECK(reparsed.blueprint == moved_bp);

        // Every non-x section must remain 100% identical to pre-edit blueprint.
        blueprint::Blueprint moved_without_ne = moved_bp;
        moved_without_ne.x.erase("node_editor");
        CHECK(moved_without_ne == pre_bp);
        CHECK(moved_bp.instrument == pre_bp.instrument);
        CHECK(moved_bp.layout == pre_bp.layout);
        CHECK(moved_bp.provenance == pre_bp.provenance);
        CHECK(moved_bp.pieces == pre_bp.pieces);
        CHECK(moved_bp.sources == pre_bp.sources);
        CHECK(moved_bp.panels == pre_bp.panels);
        CHECK(moved_bp.controls == pre_bp.controls);
        CHECK(moved_bp.states == pre_bp.states);
        CHECK(moved_bp.programs == pre_bp.programs);

        // Undo restores pre-edit Blueprint and TOML byte-for-byte.
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp() == pre_bp);
        CHECK(rig.current_toml() == pre_session_toml);

        // Redo brings moved coordinates and sibling x right back.
        REQUIRE(rig.pane->redo());
        CHECK(rig.current_bp() == moved_bp);
        CHECK(rig.current_toml() == moved_toml);

        // Auto Layout removes x.node_editor while preserving custom_ext, in one undoable step.
        const size_t before_auto = rig.undo_steps();
        REQUIRE_MESSAGE(rig.pane->graph_auto_layout(), rig.pane->error().message);
        CHECK(rig.undo_steps() == before_auto + 1);
        const blueprint::Blueprint after_auto = rig.current_bp();
        CHECK_FALSE(blueprint_has_node_editor_layout(after_auto));
        REQUIRE(after_auto.x.is_object());
        CHECK(after_auto.x["custom_ext"] == custom_ext);
        CHECK(after_auto == pre_bp);

        // Undo Auto Layout restores saved node positions.
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp() == moved_bp);
    }
}

TEST_CASE("node_editor: all 8 edge mechanisms connect, disconnect, undo, redo, and refuse invalid wires through real Session") {
    SessionGraphRig rig = open_session_rig("all8_edges", false, true);

    // Register typed live tensors in Session's Catalog so complete_instance() validates real dtype/rank.
    class TestLiveCatalogProvider : public cb::CatalogProvider {
    public:
        TestLiveCatalogProvider() {
            auto add = [&](std::string name, cb::CatalogDtype dt, std::vector<std::int64_t> shape) {
                cb::CatalogEntry e;
                e.name = name;
                e.id = "live:" + name;
                e.title = name;
                e.kind = cb::CatalogKind::live;
                e.origin.session = "test";
                e.dtype = dt;
                e.shape = std::move(shape);
                entries_.push_back(std::move(e));
            };
            add("good_f32", cb::CatalogDtype::f32, {2, 3, 4, 4});
            add("good_f32_alt", cb::CatalogDtype::f32, {4, 4});
            add("bad_i32", cb::CatalogDtype::i32, {4});
        }
        cb::CatalogListResult list(const cb::CatalogFilter& f) override {
            cb::CatalogListResult r;
            for (const auto& e : entries_) {
                if (f.prefix.empty() || e.id.rfind(f.prefix, 0) == 0) r.entries.push_back(e);
            }
            return r;
        }
        cb::CatalogDescribeResult describe(const std::string& id) override {
            cb::CatalogDescribeResult r;
            for (const auto& e : entries_) {
                if (e.id == id) {
                    r.entry = e;
                    break;
                }
            }
            return r;
        }
        cb::CatalogSampleResult sample(const std::string&, const cb::CatalogSampleRequest&) override { return {}; }
        std::uint64_t revision() const override { return 1; }

    private:
        std::vector<cb::CatalogEntry> entries_;
    };
    REQUIRE(rig.session->catalog().add_provider("test_live", std::make_shared<TestLiveCatalogProvider>()).ok());

    // Compute exact content hashes for inline pieces used to test tensor/buffer validation.
    const std::string inline_pieces_toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "All 8 Mechanisms Test"

[[piece]]
name = "buf_producer"
version = 1
description = "Publishes a vec4<f32> buffer and an f32 buffer"
[[piece.resources]]
id = "buf_good"
kind = "buffer"
element = "vec4<f32>"
count = 16
publish = true
[[piece.resources]]
id = "buf_bad"
kind = "buffer"
element = "f32"
count = 16
publish = true
[piece.derive]
passes = [{ entry = "run", workgroups = [1, 1, 1], writes = ["buf_good", "buf_bad"] }]
[piece.files]
derive = "@compute @workgroup_size(1) fn run() {}"

[[piece]]
name = "typed_consumer"
version = 1
description = "Consumes a rank 2..4 f32 tensor and a vec4<f32> buffer"
[[piece.inputs]]
name = "t_in"
kind = "tensor"
dtype = "f32"
rank_min = 2
rank_max = 4
[[piece.inputs]]
name = "b_in"
kind = "buffer"
element = "vec4<f32>"
optional = true
[[piece.params]]
name = "gain"
type = "f32"
default = 1.0
min = 0.0
max = 10.0
[piece.draw]
passes = [{ kind = "render", fragment = "fs" }]
[piece.files]
draw = "@fragment fn fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }"

[[piece]]
name = "mini_ui"
version = 1
description = "Minimal inline UI piece"
[piece.ui]
frame_ms = 4.0
[piece.files]
ui = "local function draw(ctx) ui.text('ok') end\nreturn { draw = draw }\n"
)toml";

    auto pieces_parsed = blueprint::parse_toml(inline_pieces_toml);
    REQUIRE(pieces_parsed.ok());
    REQUIRE(pieces_parsed.blueprint.pieces.size() == 3);
    const std::string h_prod = cb::programs::piece_hash(pieces_parsed.blueprint.pieces[0]);
    const std::string h_cons = cb::programs::piece_hash(pieces_parsed.blueprint.pieces[1]);
    const std::string h_ui = cb::programs::piece_hash(pieces_parsed.blueprint.pieces[2]);

    std::string toml = inline_pieces_toml + R"toml(
[[state]]
id = "threshold"
title = "Threshold"
type = "number"
default = 0.5
min = 0.0
max = 2.0

[[state]]
id = "idx_state"
title = "Index"
type = "integer"
default = 0
min = 0
max = 10

[[state]]
id = "picked_idx"
title = "Picked Index"
type = "integer"
default = 0

[[state]]
id = "lo_bound"
title = "Min Bound"
type = "number"
default = 0.0

[[state]]
id = "cmap_state"
title = "Colormap"
type = "text"
default = "viridis"
choices = ["viridis", "magma", "plasma"]

[[control]]
id = "val_slider"
kind = "slider"
title = "Gain Slider"
bind = "value"
options = { min = 0.0, max = 2.0, value = 0.5 }

[[control]]
id = "other_slider"
kind = "slider"
title = "Other Slider"
bind = "value"
options = { min = 0.0, max = 5.0, value = 1.0 }

[[source]]
id = "s_cat"
catalog = "table:run42_metrics"

[[source]]
id = "s_tens"
catalog = "tensor:attn/weights"

[[source]]
id = "s_bad_tens"
catalog = "live:bad_i32"

[[source]]
id = "s_alt_tens"
catalog = "live:good_f32_alt"

[[source]]
id = "s_chain"
from = "s_cat"

[[source]]
id = "s_sliced"
from = "s_tens"
transform = [{ op = "slice", axis = 0, index = 0 }]

[[source]]
id = "s_live"
catalog = "live:placeholder"

[[program]]
id = "wgsl_pixels"
inputs = [{ var = "x", source = "live:a" }]
params = { gain = 1.0 }
output = { kind = "pixels", width = 16, height = 16 }
wgsl = """
struct Params { gain: f32 };
@group(0) @binding(0) var<storage, read> x: array<f32>;
@group(0) @binding(1) var<storage, read_write> pixels: array<u32>;
@group(0) @binding(2) var<uniform> params: Params;
@compute @workgroup_size(1) fn run() { pixels[0] = u32(x[0] * params.gain); }
"""

[[program]]
id = "wgsl_geom"
inputs = [{ var = "x", source = "live:a" }]
output = { kind = "geometry", part = "points", panel = "scene_a", max_count = 16, arrays = ["positions"] }
wgsl = """
@group(0) @binding(0) var<storage, read> x: array<f32>;
@group(0) @binding(1) var<storage, read_write> positions: array<f32>;
@group(0) @binding(2) var<storage, read_write> count: atomic<u32>;
@compute @workgroup_size(1) fn run() { positions[0] = x[0]; atomicAdd(&count, 1u); }
"""

[[program]]
id = "piece_prod"
piece = { name = "buf_producer", version = 1, from = "inline", hash = ")toml" + h_prod + R"toml(" }

[[program]]
id = "piece_cons"
piece = { name = "typed_consumer", version = 1, from = "inline", hash = ")toml" + h_cons + R"toml(" }
bind = { t_in = "live:good_f32" }
panel = "scene_a"

[[program]]
id = "ui_prog"
piece = { name = "mini_ui", version = 1, from = "inline", hash = ")toml" + h_ui + R"toml(" }
panel = "ui_panel"

[[panel]]
id = "chart"
primitive = "series"
title = "Metrics"
bind = { y = "s_cat.loss" }

[[panel]]
id = "hm"
primitive = "heatmap"
title = "Heatmap"
bind = { values = "s_sliced" }

[[panel]]
id = "scene_a"
primitive = "scene"
title = "Scene A"
bind = { scene = "live:scene" }

[[panel.entity]]
path = "pts"
draw = "points"
bind = { positions = "s_tens" }

[[panel]]
id = "scene_b"
primitive = "scene"
title = "Scene B"
bind = { scene = "live:scene" }

[[panel]]
id = "ui_panel"
primitive = "ui"
title = "UI Panel"

[[panel]]
id = "ui_panel_b"
primitive = "ui"
title = "UI Panel B"

[layout]
split = "vertical"
children = [
  { split = "horizontal", children = ["chart", "hm", "ui_panel", "ui_panel_b"] },
  { split = "horizontal", children = ["scene_a", "scene_b", "val_slider", "other_slider"] }
]
)toml";

    rig.load_toml(toml);
    auto check_graph_has = [&](const std::string& fn, const std::string& fp, const std::string& tn,
                               const std::string& tp) {
        const NodeGraphModel g = build_node_graph(rig.current_bp());
        return g.has_edge(fn, fp, tn, tp);
    };

    // ------------------------------------------------------------------------
    // Mechanism 1: Catalog Origin (catalog -> source.in)
    // ------------------------------------------------------------------------
    {
        REQUIRE_MESSAGE(rig.pane->graph_connect("catalog:tensor:attn/weights", "out", "source:s_live", "in"),
                        rig.pane->error().message);
        const auto bp1 = rig.current_bp();
        REQUIRE(bp1.find_source("s_live")->catalog.has_value());
        CHECK(*bp1.find_source("s_live")->catalog == "tensor:attn/weights");
        CHECK(check_graph_has("catalog:tensor:attn/weights", "out", "source:s_live", "in"));

        // Disconnecting a source's sole origin is refused by blueprint.source_form, leaving blueprint untouched.
        const std::string before_fail = rig.current_toml();
        CHECK_FALSE(rig.pane->graph_disconnect("catalog:tensor:attn/weights", "out", "source:s_live", "in"));
        CHECK_FALSE(rig.pane->error().code.empty());
        CHECK(rig.current_toml() == before_fail);

        REQUIRE(rig.pane->undo());
        CHECK(*rig.current_bp().find_source("s_live")->catalog == "live:placeholder");
        REQUIRE(rig.pane->redo());
        CHECK(*rig.current_bp().find_source("s_live")->catalog == "tensor:attn/weights");
    }

    // ------------------------------------------------------------------------
    // Mechanism 2: Source Chain (source -> source.in) + cycle refusal
    // ------------------------------------------------------------------------
    {
        REQUIRE_MESSAGE(rig.pane->graph_connect("source:s_tens", "out", "source:s_chain", "in"),
                        rig.pane->error().message);
        CHECK(*rig.current_bp().find_source("s_chain")->from == "s_tens");
        CHECK(check_graph_has("source:s_tens", "out", "source:s_chain", "in"));

        // Attempting a cycle s_chain -> s_tens must be refused (blueprint.cycle) and leave blueprint untouched.
        const std::string before_cycle = rig.current_toml();
        CHECK_FALSE(rig.pane->graph_connect("source:s_chain", "out", "source:s_tens", "in"));
        CHECK(rig.pane->error().code == "blueprint.cycle");
        CHECK(rig.current_toml() == before_cycle);

        REQUIRE(rig.pane->undo());
        CHECK(*rig.current_bp().find_source("s_chain")->from == "s_cat");
        REQUIRE(rig.pane->redo());
        CHECK(*rig.current_bp().find_source("s_chain")->from == "s_tens");
    }

    // ------------------------------------------------------------------------
    // Mechanism 3: Program Input (WGSL + Piece tensor dtype/rank + buffer ElementLayout)
    // ------------------------------------------------------------------------
    {
        // 3a. Standalone WGSL program input rewired to another catalog.
        REQUIRE_MESSAGE(rig.pane->graph_connect("catalog:live:scene", "out", "program:wgsl_pixels", "x"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_program("wgsl_pixels")->inputs[0].source == "live:scene");
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().find_program("wgsl_pixels")->inputs[0].source == "live:a");
        REQUIRE(rig.pane->redo());

        // 3b. Piece instance buffer port: valid vec4<f32> succeeds; incompatible f32 refused.
        REQUIRE_MESSAGE(rig.pane->graph_connect("program:piece_prod", "buf_good", "program:piece_cons", "b_in"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_program("piece_cons")->bind.at("b_in") == "program:piece_prod/buf_good");
        CHECK(check_graph_has("program:piece_prod", "buf_good", "program:piece_cons", "b_in"));

        // Incompatible buffer ElementLayout (f32 into vec4<f32>) must be refused by complete_instance().
        const std::string before_bad_buf = rig.current_toml();
        CHECK_FALSE(rig.pane->graph_connect("program:piece_prod", "buf_bad", "program:piece_cons", "b_in"));
        CHECK_FALSE(rig.pane->error().code.empty());
        CHECK(rig.current_toml() == before_bad_buf);

        // Valid tensor rewire (f32 rank 2 into f32 rank 2..4) succeeds!
        REQUIRE_MESSAGE(rig.pane->graph_connect("catalog:live:good_f32_alt", "out", "program:piece_cons", "t_in"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_program("piece_cons")->bind.at("t_in") == "live:good_f32_alt");
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().find_program("piece_cons")->bind.at("t_in") == "live:good_f32");

        // Incompatible tensor dtype/rank (i32 rank 1 into f32 rank 2..4) must be refused by complete_instance()!
        const std::string before_bad_tens = rig.current_toml();
        CHECK_FALSE(rig.pane->graph_connect("catalog:live:bad_i32", "out", "program:piece_cons", "t_in"));
        CHECK(rig.pane->error().code == "piece.bad_binding");
        CHECK(rig.current_toml() == before_bad_tens);

        // Disconnect optional buffer input b_in, then Undo and Redo.
        REQUIRE_MESSAGE(rig.pane->graph_disconnect("program:piece_prod", "buf_good", "program:piece_cons", "b_in"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_program("piece_cons")->bind.count("b_in") == 0);
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().find_program("piece_cons")->bind.at("b_in") == "program:piece_prod/buf_good");
        REQUIRE(rig.pane->redo());
        CHECK(rig.current_bp().find_program("piece_cons")->bind.count("b_in") == 0);
    }

    // ------------------------------------------------------------------------
    // Mechanism 4: Live Bridge (standalone pixels/tensor program.out -> source.in)
    // ------------------------------------------------------------------------
    {
        REQUIRE_MESSAGE(rig.pane->graph_connect("program:wgsl_pixels", "out", "source:s_live", "in"),
                        rig.pane->error().message);
        CHECK(*rig.current_bp().find_source("s_live")->catalog == "live:program.wgsl_pixels");
        const NodeGraphModel g = build_node_graph(rig.current_bp());
        CHECK(g.has_edge("program:wgsl_pixels", "out", "source:s_live", "in"));
        bool found_live_bridge = false;
        for (const auto& e : g.edges) {
            if (e.from_node == "program:wgsl_pixels" && e.to_node == "source:s_live" &&
                e.kind == EdgeKind::live_bridge) {
                found_live_bridge = true;
            }
        }
        CHECK(found_live_bridge);
        REQUIRE(rig.pane->undo());
        CHECK(*rig.current_bp().find_source("s_live")->catalog == "tensor:attn/weights");
        REQUIRE(rig.pane->redo());
    }

    // ------------------------------------------------------------------------
    // Mechanism 5: Program Panel (piece.draw / piece.ui / wgsl_geom.geometry -> panel.program)
    // ------------------------------------------------------------------------
    {
        // Unbound draw/ui pins are exposed even when Program::panel is unset.
        {
            blueprint::Blueprint draft_bp = rig.current_bp();
            for (auto& pr : draft_bp.programs) {
                if (pr.id == "piece_cons" || pr.id == "ui_prog") pr.panel.reset();
            }
            const NodeGraphModel draft_g = build_node_graph(draft_bp);
            REQUIRE(draft_g.find_node("program:piece_cons") != nullptr);
            CHECK(draft_g.find_node("program:piece_cons")->find_pin("draw", PinDirection::output) != nullptr);
            REQUIRE(draft_g.find_node("program:ui_prog") != nullptr);
            CHECK(draft_g.find_node("program:ui_prog")->find_pin("ui", PinDirection::output) != nullptr);
        }

        // Scene drawing piece rewired scene_a -> scene_b (disconnect refused by blueprint.missing_key).
        REQUIRE_MESSAGE(rig.pane->graph_connect("program:piece_cons", "draw", "panel:scene_b", "program"),
                        rig.pane->error().message);
        REQUIRE(rig.current_bp().find_program("piece_cons")->panel.has_value());
        CHECK(*rig.current_bp().find_program("piece_cons")->panel == "scene_b");
        CHECK(check_graph_has("program:piece_cons", "draw", "panel:scene_b", "program"));
        CHECK_FALSE(rig.pane->graph_disconnect("program:piece_cons", "draw", "panel:scene_b", "program"));
        CHECK_FALSE(rig.pane->error().code.empty());
        REQUIRE(rig.pane->undo());
        CHECK(*rig.current_bp().find_program("piece_cons")->panel == "scene_a");
        REQUIRE(rig.pane->redo());
        CHECK(*rig.current_bp().find_program("piece_cons")->panel == "scene_b");

        // UI piece rewired from ui_panel -> ui_panel_b (and disconnecting a UI piece's panel is refused).
        REQUIRE_MESSAGE(rig.pane->graph_connect("program:ui_prog", "ui", "panel:ui_panel_b", "program"),
                        rig.pane->error().message);
        CHECK(*rig.current_bp().find_program("ui_prog")->panel == "ui_panel_b");
        CHECK(check_graph_has("program:ui_prog", "ui", "panel:ui_panel_b", "program"));
        CHECK_FALSE(rig.pane->graph_disconnect("program:ui_prog", "ui", "panel:ui_panel_b", "program"));
        CHECK_FALSE(rig.pane->error().code.empty());
        REQUIRE(rig.pane->undo());
        CHECK(*rig.current_bp().find_program("ui_prog")->panel == "ui_panel");

        // Standalone geometry program moved from scene_a -> scene_b.
        REQUIRE_MESSAGE(rig.pane->graph_connect("program:wgsl_geom", "geometry", "panel:scene_b", "program"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_program("wgsl_geom")->output.panel == "scene_b");
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().find_program("wgsl_geom")->output.panel == "scene_a");
        REQUIRE(rig.pane->redo());
    }

    // ------------------------------------------------------------------------
    // Mechanism 6: Panel & Entity Binding (including compound catalog -> panel!)
    // ------------------------------------------------------------------------
    {
        // 6a. Direct source -> panel.x connect & disconnect.
        REQUIRE_MESSAGE(rig.pane->graph_connect("source:s_cat", "out", "panel:chart", "x"),
                        rig.pane->error().message);
        REQUIRE(rig.current_bp().find_panel("chart")->bind.count("x") == 1);
        CHECK(rig.current_bp().find_panel("chart")->bind.at("x").bindings.front() == "s_cat.step");
        REQUIRE_MESSAGE(rig.pane->graph_disconnect("source:s_cat", ".step", "panel:chart", "x"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_panel("chart")->bind.count("x") == 0);
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().find_panel("chart")->bind.count("x") == 1);

        // 6b. Compound catalog -> panel: create a fresh catalog node not yet wrapped by any source.
        // Remove s_bad_tens first so catalog:tensor:bad_i32/ids has no wrapper source, then connect
        // catalog:table:run42_metrics? Wait: s_cat already wraps table:run42_metrics, so let's add a
        // second parquet file or remove s_cat -> test on a fresh panel bind with a new catalog!
        // Even cleaner: remove s_bad_tens -> no source wraps tensor:bad_i32/ids, then wire
        // catalog:tensor:bad_i32/ids directly to panel:ui_panel.+bind!
        REQUIRE_MESSAGE(rig.pane->graph_delete_nodes({"source:s_bad_tens"}), rig.pane->error().message);
        // Wire catalog:live:scene (referenced by scene_a.bind.scene, with NO [[source]] wrapper)
        // directly to panel:ui_panel.+bind -> creates a new [[source]] AND binds panel:ui_panel
        // in ONE atomic undo group!
        const size_t sources_before = rig.current_bp().sources.size();
        const size_t steps_before = rig.undo_steps();
        REQUIRE_MESSAGE(rig.pane->graph_connect("catalog:live:scene", "out", "panel:ui_panel", "+bind"),
                        rig.pane->error().message);
        CHECK(rig.undo_steps() == steps_before + 1);
        CHECK(rig.current_bp().sources.size() == sources_before + 1);
        CHECK_FALSE(rig.current_bp().find_panel("ui_panel")->bind.empty());
        // Single Undo reverts BOTH panel.patch AND source.add!
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().sources.size() == sources_before);
        CHECK(rig.current_bp().find_panel("ui_panel")->bind.empty());
        REQUIRE(rig.pane->redo());
        CHECK(rig.current_bp().sources.size() == sources_before + 1);
        CHECK_FALSE(rig.current_bp().find_panel("ui_panel")->bind.empty());

        // 6c. Entity slot binding & moving entity to scene_b via entity.scene -> panel:scene_b.entities.
        REQUIRE_MESSAGE(rig.pane->graph_connect("source:s_sliced", "out", "entity:scene_a/pts", "values"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_panel("scene_a")->entities[0].slots.count("values") == 1);
        REQUIRE_MESSAGE(rig.pane->graph_disconnect("source:s_sliced", "out", "entity:scene_a/pts", "values"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_panel("scene_a")->entities[0].slots.count("values") == 0);

        REQUIRE_MESSAGE(rig.pane->graph_connect("entity:scene_a/pts", "scene", "panel:scene_b", "entities"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_panel("scene_a")->entities.empty());
        REQUIRE(rig.current_bp().find_panel("scene_b")->entities.size() == 1);
        REQUIRE(rig.pane->undo());
        REQUIRE(rig.current_bp().find_panel("scene_a")->entities.size() == 1);
        CHECK(rig.current_bp().find_panel("scene_b")->entities.empty());
    }

    // ------------------------------------------------------------------------
    // Mechanism 7: State Write (control.write -> state.write & panel.pick -> state.write)
    // ------------------------------------------------------------------------
    {
        // 7a. Slider (initially bind = "value" with options.value = 0.5) -> state:threshold.write.
        REQUIRE_MESSAGE(rig.pane->graph_connect("control:val_slider", "write", "state:threshold", "write"),
                        rig.pane->error().message);
        const auto bp_ctrl = rig.current_bp();
        const auto* ctrl = bp_ctrl.find_control("val_slider");
        REQUIRE(ctrl != nullptr);
        CHECK(ctrl->bind == "state:threshold");
        CHECK_FALSE(ctrl->options.value.has_value());
        CHECK(check_graph_has("control:val_slider", "write", "state:threshold", "write"));

        REQUIRE_MESSAGE(rig.pane->graph_disconnect("control:val_slider", "write", "state:threshold", "write"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_control("val_slider")->bind == "value");
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().find_control("val_slider")->bind == "state:threshold");

        // 7b. Scene panel pick -> state:picked_idx.write.
        REQUIRE_MESSAGE(rig.pane->graph_connect("panel:scene_b", "pick", "state:picked_idx", "write"),
                        rig.pane->error().message);
        const auto bp_sel = rig.current_bp();
        REQUIRE(bp_sel.find_panel("scene_b")->options.select.has_value());
        CHECK(bp_sel.find_panel("scene_b")->options.select->state == "picked_idx");
        CHECK(bp_sel.find_panel("scene_b")->options.select->field == "index");

        REQUIRE_MESSAGE(rig.pane->graph_disconnect("panel:scene_b", "pick", "state:picked_idx", "write"),
                        rig.pane->error().message);
        CHECK_FALSE(rig.current_bp().find_panel("scene_b")->options.select.has_value());
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().find_panel("scene_b")->options.select.has_value());
    }

    // ------------------------------------------------------------------------
    // Mechanism 8: Reference (state/control/selection -> transform, control option, param, panel option, entity)
    // ------------------------------------------------------------------------
    {
        // 8a. state:idx_state.value -> source:s_sliced.step[0].index
        REQUIRE_MESSAGE(rig.pane->graph_connect("state:idx_state", "value", "source:s_sliced", "step[0].index"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_source("s_sliced")->transforms[0].references.count("index") == 1);
        REQUIRE_MESSAGE(rig.pane->graph_disconnect("state:idx_state", "value", "source:s_sliced", "step[0].index"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_source("s_sliced")->transforms[0].references.count("index") == 0);
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().find_source("s_sliced")->transforms[0].references.count("index") == 1);

        // 8b. state:lo_bound.value -> control:other_slider.ref:min (and self-reference cycle refusal).
        REQUIRE_MESSAGE(rig.pane->graph_connect("state:lo_bound", "value", "control:other_slider", "ref:min"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_control("other_slider")->options.references.count("min") == 1);
        // Self-reference control:other_slider.value -> control:other_slider.ref:max must be refused!
        const std::string before_ref_cycle = rig.current_toml();
        CHECK_FALSE(rig.pane->graph_connect("control:other_slider", "value", "control:other_slider", "ref:max"));
        CHECK_FALSE(rig.pane->error().code.empty());
        CHECK(rig.current_toml() == before_ref_cycle);
        REQUIRE_MESSAGE(rig.pane->graph_disconnect("state:lo_bound", "value", "control:other_slider", "ref:min"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_control("other_slider")->options.references.count("min") == 0);

        // 8c. state:threshold.value -> program:wgsl_pixels.param:gain
        REQUIRE_MESSAGE(rig.pane->graph_connect("state:threshold", "value", "program:wgsl_pixels", "param:gain"),
                        rig.pane->error().message);
        CHECK(blueprint::is_reference(rig.current_bp().find_program("wgsl_pixels")->params.at("gain")));
        REQUIRE_MESSAGE(rig.pane->graph_disconnect("state:threshold", "value", "program:wgsl_pixels", "param:gain"),
                        rig.pane->error().message);
        CHECK_FALSE(blueprint::is_reference(rig.current_bp().find_program("wgsl_pixels")->params.at("gain")));

        // 8d. state:cmap_state.value -> panel:hm.ref:colormap
        REQUIRE_MESSAGE(rig.pane->graph_connect("state:cmap_state", "value", "panel:hm", "ref:colormap"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_panel("hm")->options.references.count("colormap") == 1);
        REQUIRE_MESSAGE(rig.pane->graph_disconnect("state:cmap_state", "value", "panel:hm", "ref:colormap"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_panel("hm")->options.references.count("colormap") == 0);

        // 8e. panel:scene_a.pick -> entity:scene_a/pts.ref:highlight
        REQUIRE_MESSAGE(rig.pane->graph_connect("panel:scene_a", "pick", "entity:scene_a/pts", "ref:highlight"),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_panel("scene_a")->entities[0].options.contains("highlight"));
        REQUIRE_MESSAGE(rig.pane->graph_disconnect("panel:scene_a", "pick", "entity:scene_a/pts", "ref:highlight"),
                        rig.pane->error().message);
        CHECK_FALSE(rig.current_bp().find_panel("scene_a")->entities[0].options.contains("highlight"));
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_bp().find_panel("scene_a")->entities[0].options.contains("highlight"));
    }
}

TEST_CASE("node_editor: node add, layout-safe delete, refusals, and interleaved Canvas + Agent + Graph undo/redo") {
    SessionGraphRig rig = open_session_rig("add_delete_interleaved", false, true);

    const std::string base_toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "Node Add Delete Test"

[[piece]]
name = "simple_ui"
version = 1
description = "Inline piece with no required inputs"
[piece.ui]
frame_ms = 4.0
[piece.files]
ui = "local function draw(ctx) ui.text('hi') end\nreturn { draw = draw }\n"

[[source]]
id = "metrics"
catalog = "table:run42_metrics"

[[panel]]
id = "curves"
primitive = "series"
title = "Curves"
bind = { x = "metrics.step", y = "metrics.loss" }

[layout]
panel = "curves"
)toml";
    rig.load_toml(base_toml);

    // 1. Add Source (from catalog and derived from existing source, verifying collision-free IDs).
    {
        NodeAddRequest req;
        req.kind = NodeAddRequest::Kind::source_catalog;
        req.arg = "tensor:attn/weights";
        REQUIRE_MESSAGE(rig.pane->graph_add_node(req), rig.pane->error().message);
        CHECK(rig.current_bp().sources.size() == 2);

        NodeAddRequest req2;
        req2.kind = NodeAddRequest::Kind::source_from;
        req2.arg = "metrics";
        REQUIRE_MESSAGE(rig.pane->graph_add_node(req2), rig.pane->error().message);
        CHECK(rig.current_bp().sources.size() == 3);
    }

    // 2. Add State for all 5 types: number, integer, boolean, text, range.
    for (const char* st : {"number", "integer", "boolean", "text", "range"}) {
        NodeAddRequest req;
        req.kind = NodeAddRequest::Kind::state;
        req.arg = st;
        REQUIRE_MESSAGE(rig.pane->graph_add_node(req), "state " << st << ": " << rig.pane->error().message);
    }
    CHECK(rig.current_bp().states.size() == 5);

    // 3. Add Control (placed in [layout] so blueprint validates cleanly).
    {
        NodeAddRequest req;
        req.kind = NodeAddRequest::Kind::control_slider;
        req.arg = "";
        REQUIRE_MESSAGE(rig.pane->graph_add_node(req), rig.pane->error().message);
        CHECK(rig.current_bp().controls.size() == 1);
        CHECK(blueprint::validate(caliper_ui::luau_checks(), rig.current_bp()).ok());
    }

    // 4. Add Panels (scene + ui), verifying [layout] remains valid.
    {
        NodeAddRequest req_scene;
        req_scene.kind = NodeAddRequest::Kind::panel;
        req_scene.arg = "scene";
        REQUIRE_MESSAGE(rig.pane->graph_add_node(req_scene), rig.pane->error().message);

        NodeAddRequest req_ui;
        req_ui.kind = NodeAddRequest::Kind::panel;
        req_ui.arg = "ui";
        REQUIRE_MESSAGE(rig.pane->graph_add_node(req_ui), rig.pane->error().message);
        CHECK(rig.current_bp().panels.size() == 3);
        CHECK(blueprint::validate(caliper_ui::luau_checks(), rig.current_bp()).ok());
    }

    // 5. Add inline Piece (auto-binds to UI panel).
    {
        NodeAddRequest req;
        req.kind = NodeAddRequest::Kind::piece;
        req.arg = "inline/simple_ui@1";
        REQUIRE_MESSAGE(rig.pane->graph_add_node(req), rig.pane->error().message);
        REQUIRE(rig.current_bp().programs.size() == 1);
        CHECK(rig.current_bp().programs[0].panel.has_value());
        CHECK(blueprint::validate(caliper_ui::luau_checks(), rig.current_bp()).ok());
    }

    // 6. Add Scene Entity into the newly created scene panel.
    std::string scene_panel_id;
    for (const auto& p : rig.current_bp().panels)
        if (p.primitive == blueprint::Primitive::scene) scene_panel_id = p.id;
    REQUIRE_FALSE(scene_panel_id.empty());
    {
        NodeAddRequest req;
        req.kind = NodeAddRequest::Kind::entity;
        req.arg = "points";
        req.target_panel = scene_panel_id;
        REQUIRE_MESSAGE(rig.pane->graph_add_node(req), rig.pane->error().message);
        REQUIRE(rig.current_bp().find_panel(scene_panel_id)->entities.size() == 1);
        CHECK(blueprint::validate(caliper_ui::luau_checks(), rig.current_bp()).ok());
    }

    // 7. Refusals: virtual nodes cannot be deleted; referenced source cannot be deleted.
    {
        const std::string before = rig.current_toml();
        CHECK_FALSE(rig.pane->graph_delete_nodes({"catalog:table:run42_metrics"}));
        CHECK_FALSE(rig.pane->error().code.empty());
        CHECK_FALSE(rig.pane->graph_delete_nodes({"state:cursor"}));
        CHECK_FALSE(rig.pane->error().code.empty());
        // Source `metrics` is still referenced by `curves` and derived source -> source.in_use refusal.
        CHECK_FALSE(rig.pane->graph_delete_nodes({"source:metrics"}));
        CHECK_FALSE(rig.pane->error().code.empty());
        CHECK(rig.current_toml() == before);
    }

    // 8. Delete panel & control cleanly removes them from [layout] and passes blueprint::validate!
    {
        const std::string ctrl_id = rig.current_bp().controls[0].id;
        const std::string ent_path = rig.current_bp().find_panel(scene_panel_id)->entities[0].path;
        REQUIRE_MESSAGE(rig.pane->graph_delete_nodes({"entity:" + scene_panel_id + "/" + ent_path}),
                        rig.pane->error().message);
        CHECK(rig.current_bp().find_panel(scene_panel_id)->entities.empty());

        REQUIRE_MESSAGE(rig.pane->graph_delete_nodes({"panel:" + scene_panel_id}), rig.pane->error().message);
        CHECK(rig.current_bp().find_panel(scene_panel_id) == nullptr);
        CHECK(blueprint::validate(caliper_ui::luau_checks(), rig.current_bp()).ok());

        REQUIRE_MESSAGE(rig.pane->graph_delete_nodes({"control:" + ctrl_id}), rig.pane->error().message);
        CHECK(rig.current_bp().find_control(ctrl_id) == nullptr);
        CHECK(blueprint::validate(caliper_ui::luau_checks(), rig.current_bp()).ok());

        // Entity add with no scene panel left must cleanly refuse.
        NodeAddRequest bad_ent;
        bad_ent.kind = NodeAddRequest::Kind::entity;
        bad_ent.arg = "points";
        CHECK_FALSE(rig.pane->graph_add_node(bad_ent));
        CHECK_FALSE(rig.pane->error().code.empty());
    }

    // 9. Interleaved Canvas + Agent + Graph Undo/Redo on shared workspace history.
    {
        const std::string snap0 = rig.current_toml();
        const size_t base_steps = rig.undo_steps();

        // Step A (Canvas): edit panel title via Canvas Properties (BuilderPane::set_title).
        rig.pane->focus_panel("curves");
        REQUIRE_MESSAGE(rig.pane->set_title("Loss Plot"), rig.pane->error().message);
        const std::string snap1 = rig.current_toml();
        CHECK(rig.undo_steps() == base_steps + 1);

        // Step B (Agent): invoke state.create directly from CommandOrigin::agent.
        rig.session->set_review(cb::CommandOrigin::agent, false);
        const auto ag = rig.invoke("state.create",
                                   {{"id", "agent_gain"}, {"type", "number"}, {"default", 1.5}},
                                   cb::CommandOrigin::agent);
        REQUIRE_MESSAGE(ag.ok, ag.error.message);
        rig.pane->update();
        const std::string snap2 = rig.current_toml();
        CHECK(rig.undo_steps() == base_steps + 2);

        // Step C (Graph): commit node position drag.
        REQUIRE_MESSAGE(rig.pane->graph_commit_positions({{"panel:curves", {320.0, 140.0}}}),
                        rig.pane->error().message);
        const std::string snap3 = rig.current_toml();
        CHECK(rig.undo_steps() == base_steps + 3);

        // Step D (Graph): delete the agent-created state node.
        REQUIRE_MESSAGE(rig.pane->graph_delete_nodes({"state:agent_gain"}), rig.pane->error().message);
        const std::string snap4 = rig.current_toml();
        CHECK(rig.undo_steps() == base_steps + 4);
        CHECK(rig.current_bp().find_state("agent_gain") == nullptr);

        // Undo all 4 interleaved steps and check every snapshot byte-for-byte.
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_toml() == snap3);
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_toml() == snap2);
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_toml() == snap1);
        REQUIRE(rig.pane->undo());
        CHECK(rig.current_toml() == snap0);

        // Redo all 4 interleaved steps back to snap4.
        REQUIRE(rig.pane->redo());
        CHECK(rig.current_toml() == snap1);
        REQUIRE(rig.pane->redo());
        CHECK(rig.current_toml() == snap2);
        REQUIRE(rig.pane->redo());
        CHECK(rig.current_toml() == snap3);
        REQUIRE(rig.pane->redo());
        CHECK(rig.current_toml() == snap4);
    }
}

TEST_CASE("node_editor: headless ImGui mouse pin-drag wiring, node drag persistence, pure click, Delete key, and Undo/Redo snap-back") {
    SessionGraphRig rig = open_session_rig("headless_mouse_edit", false, true);

    rig.load_toml(kMouseBlueprint, "mouse_test");
    REQUIRE(rig.pane->open_blueprint().has_value());
    REQUIRE_FALSE(rig.pane->open_blueprint()->dirty);

    HeadlessImGui ui(1440.0f, 900.0f);
    ui.draw_frame(*rig.pane);
    ui.draw_frame(*rig.pane);

    // 1. Mode bar exposes + Add, Auto Layout, and Reset View.
    BlueprintRect add_rect, auto_rect, reset_rect;
    CHECK(rig.pane->item_rect("graph:add", &add_rect));
    CHECK(rig.pane->item_rect("graph:auto_layout", &auto_rect));
    CHECK(rig.pane->item_rect("graph:reset_view", &reset_rect));

    // 2. Pure click selection emits zero commands and keeps Document::dirty() false.
    BlueprintRect chart_rect0;
    REQUIRE(rig.pane->item_rect("graph:node:panel:chart", &chart_rect0));
    const size_t steps_after_load = rig.undo_steps();
    ui.click_point(*rig.pane, chart_rect0.x + chart_rect0.w * 0.5f, chart_rect0.y + 12.0f);
    CHECK(rig.pane->selected_graph_node() == "panel:chart");
    CHECK(rig.pane->focused_panel() == "chart");
    CHECK(rig.undo_steps() == steps_after_load);
    CHECK_FALSE(rig.pane->open_blueprint()->dirty);

    // 3. Mouse drag from output pin source:metrics:out -> input pin panel:chart:x creates a wire.
    BlueprintRect src_out_pin, dst_x_pin;
    REQUIRE(rig.pane->item_rect("graph:pin:source:metrics:out", &src_out_pin));
    REQUIRE(rig.pane->item_rect("graph:pin:panel:chart:x", &dst_x_pin));
    drag_mouse(ui, *rig.pane, src_out_pin.x + src_out_pin.w * 0.5f, src_out_pin.y + src_out_pin.h * 0.5f,
               dst_x_pin.x + dst_x_pin.w * 0.5f, dst_x_pin.y + dst_x_pin.h * 0.5f, 14);

    REQUIRE(rig.current_bp().find_panel("chart")->bind.count("x") == 1);
    CHECK(rig.current_bp().find_panel("chart")->bind.at("x").bindings.front() == "metrics.step");
    CHECK(rig.undo_steps() == steps_after_load + 1);
    CHECK(rig.pane->open_blueprint()->dirty);

    // 4. Mouse drag of node panel:chart persists coordinates in x.node_editor in ONE undo step.
    BlueprintRect chart_before_drag;
    REQUIRE(rig.pane->item_rect("graph:node:panel:chart", &chart_before_drag));
    const float drag_x0 = chart_before_drag.x + chart_before_drag.w * 0.5f;
    const float drag_y0 = chart_before_drag.y + 12.0f;
    drag_mouse(ui, *rig.pane, drag_x0, drag_y0, drag_x0 + 110.0f, drag_y0 + 75.0f, 12);

    CHECK(rig.undo_steps() == steps_after_load + 2);
    REQUIRE(blueprint_has_node_editor_layout(rig.current_bp()));
    check_node_editor_ext_valid(rig.current_bp().x);
    CHECK(rig.current_bp().x["node_editor"]["pos"].contains("panel:chart"));

    BlueprintRect chart_after_drag;
    REQUIRE(rig.pane->item_rect("graph:node:panel:chart", &chart_after_drag));
    CHECK(std::fabs((chart_after_drag.x - chart_before_drag.x) - 110.0f) < 12.0f);
    CHECK(std::fabs((chart_after_drag.y - chart_before_drag.y) - 75.0f) < 12.0f);

    // 5. Cmd/Ctrl+Z undoes node drag and snaps node immediately back to pre-drag coordinates!
    press_key(ui, *rig.pane, ImGuiKey_Z, ImGuiMod_Ctrl);
    CHECK(rig.undo_steps() == steps_after_load + 1);
    CHECK_FALSE(blueprint_has_node_editor_layout(rig.current_bp()));
    BlueprintRect chart_after_undo;
    REQUIRE(rig.pane->item_rect("graph:node:panel:chart", &chart_after_undo));
    CHECK(std::fabs(chart_after_undo.x - chart_before_drag.x) < 2.0f);
    CHECK(std::fabs(chart_after_undo.y - chart_before_drag.y) < 2.0f);

    // 6. Shift+Cmd/Ctrl+Z redoes node drag and moves node back to dragged coordinates!
    press_key(ui, *rig.pane, ImGuiKey_Z, ImGuiMod_Ctrl | ImGuiMod_Shift);
    CHECK(rig.undo_steps() == steps_after_load + 2);
    CHECK(blueprint_has_node_editor_layout(rig.current_bp()));
    BlueprintRect chart_after_redo;
    REQUIRE(rig.pane->item_rect("graph:node:panel:chart", &chart_after_redo));
    CHECK(std::fabs(chart_after_redo.x - chart_after_drag.x) < 2.0f);
    CHECK(std::fabs(chart_after_redo.y - chart_after_drag.y) < 2.0f);

    // 7. Clicking Auto Layout in the mode bar clears x.node_editor and restores automatic layout.
    REQUIRE(rig.pane->item_rect("graph:auto_layout", &auto_rect));
    ui.click_point(*rig.pane, auto_rect.x + auto_rect.w * 0.5f, auto_rect.y + auto_rect.h * 0.5f);
    ui.draw_frame(*rig.pane);
    CHECK_FALSE(blueprint_has_node_editor_layout(rig.current_bp()));

    // 8. Select wire and press Delete key to disconnect it, then Cmd/Ctrl+Z restores it.
    BlueprintRect edge_rect;
    REQUIRE(rig.pane->item_rect("graph:edge:source:metrics:.step->panel:chart:x", &edge_rect));
    ui.click_point(*rig.pane, edge_rect.x + edge_rect.w * 0.5f, edge_rect.y + edge_rect.h * 0.5f);
    press_key(ui, *rig.pane, ImGuiKey_Delete);
    CHECK(rig.current_bp().find_panel("chart")->bind.count("x") == 0);
    press_key(ui, *rig.pane, ImGuiKey_Z, ImGuiMod_Ctrl);
    CHECK(rig.current_bp().find_panel("chart")->bind.count("x") == 1);

    // 9. Select unused state node and press Delete key to remove it, then Cmd/Ctrl+Z restores it.
    BlueprintRect state_rect;
    REQUIRE(rig.pane->item_rect("graph:node:state:unused_flag", &state_rect));
    ui.click_point(*rig.pane, state_rect.x + state_rect.w * 0.5f, state_rect.y + 12.0f);
    CHECK(rig.pane->selected_graph_node() == "state:unused_flag");
    press_key(ui, *rig.pane, ImGuiKey_Delete);
    CHECK(rig.current_bp().find_state("unused_flag") == nullptr);
    press_key(ui, *rig.pane, ImGuiKey_Z, ImGuiMod_Ctrl);
    CHECK(rig.current_bp().find_state("unused_flag") != nullptr);
}

TEST_CASE("node_editor: a dropped wire applies while the command of another client waits") {
    SessionGraphRig rig = open_session_rig("wire_waiting_client", false, true);
    rig.load_toml(kMouseBlueprint, "wire_drop");
    HeadlessImGui ui(1440.0f, 900.0f);
    ui.draw_frame(*rig.pane);
    ui.draw_frame(*rig.pane);
    BlueprintRect from, to;
    REQUIRE(rig.pane->item_rect("graph:pin:source:metrics:out", &from));
    REQUIRE(rig.pane->item_rect("graph:pin:panel:chart:x", &to));
    auto& queue = rig.session->queue();
    queue.bind_to_current_thread([](auto) { return true; });  // The queue of the app: a draw cannot drain it.
    cb::CommandInvocation read;
    read.name = "blueprint.get";
    read.origin = cb::CommandOrigin::mcp;
    auto other = queue.submit(std::move(read));
    drag_mouse(ui, *rig.pane, from.x + from.w * 0.5f, from.y + from.h * 0.5f, to.x + to.w * 0.5f,
               to.y + to.h * 0.5f, 14);
    CHECK_MESSAGE(!rig.pane->error(), rig.pane->error().code);
    CHECK(other.wait_for(std::chrono::seconds(0)) != std::future_status::ready);  // It waited through the drop.
    queue.drain();
    CHECK(other.get().ok);
    rig.session->publish_frame();
    rig.pane->update();
    REQUIRE(rig.current_bp().find_panel("chart")->bind.count("x") == 1);
    CHECK(rig.current_bp().find_panel("chart")->bind.at("x").bindings.front() == "metrics.step");
}

TEST_CASE("node_editor: F5 post-add popup selection persists to next frame and slider bounds stay ordered") {
    SessionGraphRig rig = open_session_rig("f5_popup_and_slider", false, true);

    const std::string toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "F5 Popup And Slider Bounds"

[[state]]
id = "hi_min"
type = "number"
default = 25.0
min = 20.0

[[state]]
id = "neg_max"
type = "number"
default = -10.0
max = -5.0

[[state]]
id = "unbounded_hi"
type = "number"
default = 50.0

[[source]]
id = "metrics"
catalog = "table:run42_metrics"

[[panel]]
id = "chart"
primitive = "series"
bind = { x = "metrics.step", y = "metrics.loss" }

[layout]
panel = "chart"
)toml";
    rig.load_toml(toml, "f5_test");

    // 1. Slider bounds derived relative to whichever state bound is present so min < max always holds.
    {
        REQUIRE_MESSAGE(rig.pane->graph_add_node({NodeAddRequest::Kind::control_slider, "hi_min", {}}),
                        rig.pane->error().message);
        const auto bp1 = rig.current_bp();
        const auto* c1 = bp1.find_control("hi_min_slider");
        REQUIRE(c1 != nullptr);
        REQUIRE(c1->options.min.has_value());
        REQUIRE(c1->options.max.has_value());
        CHECK(*c1->options.min == 20.0);
        CHECK(*c1->options.min < *c1->options.max);

        REQUIRE_MESSAGE(rig.pane->graph_add_node({NodeAddRequest::Kind::control_slider, "neg_max", {}}),
                        rig.pane->error().message);
        const auto bp2 = rig.current_bp();
        const auto* c2 = bp2.find_control("neg_max_slider");
        REQUIRE(c2 != nullptr);
        REQUIRE(c2->options.min.has_value());
        REQUIRE(c2->options.max.has_value());
        CHECK(*c2->options.max == -5.0);
        CHECK(*c2->options.min < *c2->options.max);

        REQUIRE_MESSAGE(rig.pane->graph_add_node({NodeAddRequest::Kind::control_slider, "unbounded_hi", {}}),
                        rig.pane->error().message);
        const auto bp3 = rig.current_bp();
        const auto* c3 = bp3.find_control("unbounded_hi_slider");
        REQUIRE(c3 != nullptr);
        REQUIRE(c3->options.min.has_value());
        REQUIRE(c3->options.max.has_value());
        CHECK(*c3->options.min < *c3->options.max);
        CHECK(*c3->options.max >= 50.0);
    }

    // 2. Real + Add popup flow: clicking + Add -> State -> Number selects state:number on the next frame!
    HeadlessImGui ui(1440.0f, 900.0f);
    ui.draw_frame(*rig.pane);
    ui.draw_frame(*rig.pane);

    // Select panel:chart first so we verify post-add selection actually moves to the newly created state.
    BlueprintRect chart_rect;
    REQUIRE(rig.pane->item_rect("graph:node:panel:chart", &chart_rect));
    ui.click_point(*rig.pane, chart_rect.x + chart_rect.w * 0.5f, chart_rect.y + 12.0f);
    CHECK(rig.pane->selected_graph_node() == "panel:chart");

    // Click "+ Add" in the mode bar to open ##graph.add_popup.
    BlueprintRect add_btn;
    REQUIRE(rig.pane->item_rect("graph:add", &add_btn));
    ui.click_point(*rig.pane, add_btn.x + add_btn.w * 0.5f, add_btn.y + add_btn.h * 0.5f);
    ui.draw_frame(*rig.pane);

    // Move mouse over "State" menu item inside ##graph.add_popup (second row, ~32px down from popup top).
    ImGuiIO& io = ImGui::GetIO();
    const float state_x = add_btn.x + 28.0f;
    const float state_y = add_btn.y + add_btn.h + 32.0f;
    io.AddMousePosEvent(state_x, state_y);
    ui.draw_frame(*rig.pane);
    ui.draw_frame(*rig.pane);

    // Click "Number" in the opened State submenu (to the right of the popup, top row of submenu).
    ImGuiWindow* sub = ImGui::FindWindowByName("State");
    if (!sub) {
        // Fallback: search active popup windows for the submenu opened by BeginMenu("State").
        for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) {
            if (w && w->Active && (w->Flags & ImGuiWindowFlags_Popup) && std::string(w->Name).find("State") != std::string::npos) {
                sub = w;
                break;
            }
        }
    }
    REQUIRE(sub != nullptr);
    const float num_x = sub->Pos.x + sub->Size.x * 0.5f;
    const float num_y = sub->Pos.y + 14.0f;
    ui.click_point(*rig.pane, num_x, num_y);
    // Next frame projects state:number into state.model and applies pending_select_node!
    ui.draw_frame(*rig.pane);
    ui.draw_frame(*rig.pane);

    REQUIRE(rig.current_bp().find_state("number") != nullptr);
    CHECK(rig.pane->selected_graph_node() == "state:number");

    // Pressing Delete immediately removes the newly selected state node!
    press_key(ui, *rig.pane, ImGuiKey_Delete);
    CHECK(rig.current_bp().find_state("number") == nullptr);
}

TEST_CASE("node_editor: Auto Layout button is always enabled, frames without commands when unsaved, and clears saved positions after drag") {
    SessionGraphRig rig = open_session_rig("auto_layout_always_enabled", false, true);

    const std::string toml = R"toml(
caliper_blueprint = 4

[instrument]
title = "Always-On Auto Layout"

[[source]]
id = "metrics"
catalog = "table:run42_metrics"

[[panel]]
id = "chart"
primitive = "series"
title = "Loss"
bind = { x = "metrics.step", y = "metrics.loss" }

[layout]
panel = "chart"
)toml";
    rig.load_toml(toml, "auto_layout_test");
    REQUIRE(rig.pane->open_blueprint().has_value());
    REQUIRE_FALSE(rig.pane->open_blueprint()->dirty);
    REQUIRE_FALSE(blueprint_has_node_editor_layout(rig.current_bp()));

    HeadlessImGui ui(1440.0f, 900.0f);
    ui.draw_frame(*rig.pane);
    ui.draw_frame(*rig.pane);

    BlueprintRect auto_rect, canvas_rect, chart_initial;
    REQUIRE(rig.pane->item_rect("graph:auto_layout", &auto_rect));
    REQUIRE(rig.pane->item_rect("graph:canvas", &canvas_rect));
    REQUIRE(rig.pane->item_rect("graph:node:panel:chart", &chart_initial));

    // 1. Pan the canvas using middle-button drag on empty space so the node moves on screen.
    {
        ImGuiIO& io = ImGui::GetIO();
        const float px0 = canvas_rect.x + 24.0f;
        const float py0 = canvas_rect.bottom() - 24.0f;
        io.AddMousePosEvent(px0, py0);
        ui.draw_frame(*rig.pane);
        io.AddMouseButtonEvent(2, true);
        ui.draw_frame(*rig.pane);
        io.AddMousePosEvent(px0 + 140.0f, py0 + 60.0f);
        ui.draw_frame(*rig.pane);
        io.AddMouseButtonEvent(2, false);
        ui.draw_frame(*rig.pane);
        ui.draw_frame(*rig.pane);
    }
    BlueprintRect chart_panned;
    REQUIRE(rig.pane->item_rect("graph:node:panel:chart", &chart_panned));
    CHECK(std::fabs(chart_panned.x - chart_initial.x) > 40.0f);

    // 2. Clicking Auto Layout with NO saved x.node_editor succeeds, frames back to initial view,
    //    emits 0 blueprint commands, and keeps Document::dirty() == false.
    const size_t steps_before = rig.undo_steps();
    ui.click_point(*rig.pane, auto_rect.x + auto_rect.w * 0.5f, auto_rect.y + auto_rect.h * 0.5f);
    ui.draw_frame(*rig.pane);
    CHECK(rig.undo_steps() == steps_before);
    CHECK_FALSE(rig.pane->open_blueprint()->dirty);
    CHECK_FALSE(blueprint_has_node_editor_layout(rig.current_bp()));
    BlueprintRect chart_reframed;
    REQUIRE(rig.pane->item_rect("graph:node:panel:chart", &chart_reframed));
    CHECK(std::fabs(chart_reframed.x - chart_initial.x) < 2.0f);
    CHECK(std::fabs(chart_reframed.y - chart_initial.y) < 2.0f);

    // 3. Drag panel:chart to persist x.node_editor, then click Auto Layout to clear it in 1 undoable step.
    const float dx0 = chart_reframed.x + chart_reframed.w * 0.5f;
    const float dy0 = chart_reframed.y + 12.0f;
    drag_mouse(ui, *rig.pane, dx0, dy0, dx0 + 95.0f, dy0 + 65.0f, 12);
    REQUIRE(blueprint_has_node_editor_layout(rig.current_bp()));
    CHECK(rig.undo_steps() == steps_before + 1);

    REQUIRE(rig.pane->item_rect("graph:auto_layout", &auto_rect));
    ui.click_point(*rig.pane, auto_rect.x + auto_rect.w * 0.5f, auto_rect.y + auto_rect.h * 0.5f);
    ui.draw_frame(*rig.pane);
    CHECK_FALSE(blueprint_has_node_editor_layout(rig.current_bp()));
    CHECK(rig.undo_steps() == steps_before + 2);
    REQUIRE(rig.pane->undo());
    CHECK(blueprint_has_node_editor_layout(rig.current_bp()));
}
