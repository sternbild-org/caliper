// Node Graph Piece Projection
#include "support/builder/node_editor_case_fixtures.h"

#include "app/builder/node_editor_model.h"

#include <core/blueprint/format.h>
#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <string>

using namespace caliper_host;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;
using caliper_test::node_editor::check_unique_imnodes_ids;

TEST_CASE("node_editor: workspace piece outputs, live_bridge filtering, and scene piece publishing ui resource") {
    const std::string toml = R"toml(
caliper_blueprint = 4
[instrument]
title = "Piece And Bridge Edge Cases"

[[piece]]
name = "scene_with_ui_res"
version = 1
description = "Scene piece publishing a buffer named ui"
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

[[piece]]
name = "res_consumer"
version = 1
description = "Consumes a published buffer"
[[piece.inputs]]
name = "buf_in"
kind = "buffer"
element = "vec4<f32>"
[piece.draw]
passes = [{ kind = "render", fragment = "fs" }]

[[program]]
id = "ws_prod"
piece = { name = "ws_producer", version = 1, from = "workspace", hash = "sha256:0000000000000000000000000000000000000000000000000000000000000000" }

[[program]]
id = "ws_legacy"
piece = { name = "ws_legacy_piece", version = 1, from = "workspace", hash = "sha256:0000000000000000000000000000000000000000000000000000000000000000" }

[[program]]
id = "tensor_prog"
inputs = [{ var = "x", source = "live:in_tensor" }]
output = { kind = "tensor", shape = [8] }
wgsl = "@compute @workgroup_size(1) fn main() {}"

[[program]]
id = "pixels_prog"
inputs = [{ var = "x", source = "live:in_pixels" }]
output = { kind = "pixels", width = 16, height = 16 }
wgsl = "@compute @workgroup_size(1) fn main() {}"

[[program]]
id = "geom_prog"
inputs = [{ var = "x", source = "live:in_geom" }]
output = { kind = "geometry", part = "points", panel = "scene3d", max_count = 16, arrays = ["positions"] }
wgsl = "@compute @workgroup_size(1) fn main() {}"

[[program]]
id = "scene_prod"
piece = { name = "scene_with_ui_res", version = 1, from = "inline", hash = "sha256:0000000000000000000000000000000000000000000000000000000000000000" }
panel = "scene3d"

[[program]]
id = "scene_cons"
piece = { name = "res_consumer", version = 1, from = "inline", hash = "sha256:0000000000000000000000000000000000000000000000000000000000000000" }
bind = { buf_in = "program:scene_prod/ui" }
panel = "scene3d"

[[source]]
id = "from_tensor"
catalog = "live:program.tensor_prog"

[[source]]
id = "from_pixels"
catalog = "live:program.pixels_prog"

[[source]]
id = "from_geom"
catalog = "live:program.geom_prog"

[[source]]
id = "from_piece"
catalog = "live:program.ws_prod"

[[panel]]
id = "scene3d"
primitive = "scene"
)toml";

    const auto parsed = blueprint::parse_toml(toml);
    std::string diags;
    for (const auto& d : parsed.diagnostics) diags += d.code + ": " + d.message + " at " + d.path + "\n";
    REQUIRE_MESSAGE(parsed.ok(), diags);

    const json piece_list = {
        {"pieces",
         {{{"name", "ws_producer"},
           {"version", 1},
           {"from", "workspace"},
           {"draws", true},
           {"derives", true},
           {"inputs", {"raw_in"}},
           {"params", {"gain"}},
           {"outputs", {"mesh_verts", {{"id", "normals"}, {"kind", "texture"}}}}},
          {{"name", "ws_legacy_piece"},
           {"version", 1},
           {"from", "workspace"},
           {"draws", false},
           {"resources", {"legacy_buf"}}}}}};

    const NodeGraphModel g = build_node_graph(parsed.blueprint, make_default_piece_lookup(parsed.blueprint, &piece_list));
    check_unique_imnodes_ids(g);

    // Workspace piece "outputs" key populates published resource pins without any consumer.
    const GraphNode* ws = g.find_node("program:ws_prod");
    REQUIRE(ws != nullptr);
    CHECK(ws->find_pin("raw_in", PinDirection::input) != nullptr);
    CHECK(ws->find_pin("param:gain", PinDirection::input) != nullptr);
    CHECK(ws->find_pin("mesh_verts", PinDirection::output) != nullptr);
    CHECK(ws->find_pin("normals", PinDirection::output) != nullptr);

    // Fallback to "resources" works only when "outputs" is absent.
    const GraphNode* ws_leg = g.find_node("program:ws_legacy");
    REQUIRE(ws_leg != nullptr);
    CHECK(ws_leg->find_pin("legacy_buf", PinDirection::output) != nullptr);

    // live_bridge_program_id bridges standalone tensor and pixels programs only.
    CHECK(g.has_edge("program:tensor_prog", "out", "source:from_tensor", "in"));
    CHECK(g.find_node("catalog:live:program.tensor_prog") == nullptr);
    CHECK(g.has_edge("program:pixels_prog", "out", "source:from_pixels", "in"));
    CHECK(g.find_node("catalog:live:program.pixels_prog") == nullptr);

    // Geometry programs and piece instances stay as catalog origins so edges are not dropped.
    CHECK(g.find_node("catalog:live:program.geom_prog") != nullptr);
    CHECK(g.has_edge("catalog:live:program.geom_prog", "out", "source:from_geom", "in"));
    CHECK(g.find_node("catalog:live:program.ws_prod") != nullptr);
    CHECK(g.has_edge("catalog:live:program.ws_prod", "out", "source:from_piece", "in"));

    // Scene piece publishing a resource named "ui" still wires "draw" to its scene panel
    // and keeps "ui" wired to downstream resource consumers.
    const GraphNode* scene_prod = g.find_node("program:scene_prod");
    REQUIRE(scene_prod != nullptr);
    CHECK(scene_prod->find_pin("ui", PinDirection::output) != nullptr);
    CHECK(scene_prod->find_pin("draw", PinDirection::output) != nullptr);
    CHECK(g.has_edge("program:scene_prod", "draw", "panel:scene3d", "program"));
    CHECK_FALSE(g.has_edge("program:scene_prod", "ui", "panel:scene3d", "program"));
    CHECK(g.has_edge("program:scene_prod", "ui", "program:scene_cons", "buf_in"));
}
