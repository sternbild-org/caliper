#pragma once
// Tests of the sources of pieces and the piece commands (piece_commands.h,
// design/programmable-graphics.md: Piece Files, Piece Sources, Versions and
// Pins, Piece Commands): the seven commands on the library, the workspace and
// the inline pieces, the hash and the pins of program.create and
// program.patch, and a test for each refusal of a path that would leave the
// workspace's pieces folder.
#include "runtime/interface_engine/luau_checks.h"
#include "core/session/tests/helpers.h"

#include <core/commands/command_table.h>
#include <compute/programs/pieces.h>
#include <compute/programs/sandbox.h>
#include <core/session/events.h>
#include <core/session/page_snapshot.h>
#include <core/session/piece_commands.h>
#include <core/session/session.h>
#include "protocol/caliper_codes.gen.h"

#include <doctest/doctest.h>

#include <fstream>
#include <set>

using namespace caliper_builder;
using namespace session_test;

namespace {

const char* const kFieldDraw =
    "@fragment\nfn fs(in: CaliperFullscreen) -> @location(0) vec4<f32> {\n"
    "    return colormap::magma(in.uv.x * params.gain);\n}\n";

// A draw-only piece with one parameter, as an agent writes it for piece.update.
json uv_field(const std::string& name = "uv_field") {
    return {{"name", name},
            {"description", "A field of the uv coordinates"},
            {"imports", {"colormap@1"}},
            {"params", {{{"name", "gain"}, {"default", 1.0}, {"min", 0.0}, {"max", 4.0}}}},
            {"draw", {{"camera", "none"}, {"passes", {{{"kind", "render"}, {"fragment", "fs"}}}}}},
            {"files", {{"draw", kFieldDraw}}}};
}

// A piece with a tensor input and a published buffer that a second piece reads.
json rows_piece() {
    return {{"name", "rows"},
            {"inputs", {{{"name", "w"}, {"kind", "tensor"}, {"rank_min", 2}, {"rank_max", 2}}}},
            {"resources", {{{"id", "row"}, {"kind", "buffer"}, {"element", "f32"}, {"count", 64}}}},
            {"derive", {{"passes", {{{"entry", "copy"}, {"writes", {"row"}}}}}}},
            {"files",
             {{"derive", "@compute @workgroup_size(64)\nfn copy(@builtin(global_invocation_id) id: vec3<u32>) {\n"
                         "    row[id.x] = w[id.x];\n}\n"}}}};
}

json bars_piece() {
    return {{"name", "bars"},
            {"inputs", {{{"name", "values"}, {"kind", "buffer"}, {"element", "f32"}}}},
            {"draw", {{"camera", "none"}, {"passes", {{{"kind", "render"}, {"fragment", "fs"}}}}}},
            {"files",
             {{"draw", "@fragment\nfn fs(in: CaliperFullscreen) -> @location(0) vec4<f32> {\n"
                       "    return vec4<f32>(values[0], in.uv, 1.0);\n}\n"}}}};
}

std::unique_ptr<Session> piece_session(const std::string& name, std::string* workspace = nullptr) {
    const std::string ws = fresh_dir(name) + "/workspace";
    if (workspace) *workspace = ws;
    auto s = open_session(caliper_ui::luau_checks(), ws);
    ok(*s, "blueprint.new");
    ok(*s, "panel.create", {{"id", "world"}, {"primitive", "scene"}, {"bind", {{"scene", "live:model"}}}});
    return s;
}

// A small library for the commands that read it: one piece, two versions.
const PieceLibrary& test_library() {
    static const std::string v1 =
        "name = \"glow\"\nversion = 1\ndescription = \"A glow\"\n\n[draw]\ncamera = \"none\"\n"
        "passes = [{ kind = \"render\", fragment = \"fs\" }]\n";
    static const std::string v2 =
        "name = \"glow\"\nversion = 2\ndescription = \"A brighter glow\"\n\n[draw]\ncamera = \"none\"\n"
        "passes = [{ kind = \"render\", fragment = \"fs\" }]\n";
    static const std::string draw =
        "@fragment\nfn fs(in: CaliperFullscreen) -> @location(0) vec4<f32> { return vec4<f32>(in.uv, 0.0, 1.0); }\n";
    static const PieceLibrary library({{"lib/colormap/1.wgsl", "// x\n"},
                                       {"pieces/glow/1/draw.wgsl", draw},
                                       {"pieces/glow/1/piece.toml", v1},
                                       {"pieces/glow/2/draw.wgsl", draw},
                                       {"pieces/glow/2/piece.toml", v2},
                                       {"pieces/stray/1/piece.toml", "name = \"other\"\n"}});
    return library;
}

CommandOutput with_library(const std::string& name, const json& args, const blueprint::Blueprint& blueprint,
                           const std::string& workspace) {
    CommandInvocation inv;
    inv.name = name;
    inv.args = args;
    const CommandDescriptor* d = find_command_descriptor(name);
    REQUIRE(d);
    CommandContext ctx{inv, *d};
    return piece_command(caliper_ui::luau_checks(), ctx, blueprint, workspace, test_library());
}

bool has_code(const json& messages, const std::string& code) {
    for (const json& m : messages)
        if (m.value("code", "") == code) return true;
    return false;
}

PageSnapshot read_page_snapshot(const json& reply) {
    PageSnapshotDecode decoded = page_snapshot_from_json(reply);
    REQUIRE_MESSAGE(decoded.ok(), decoded.why);
    return std::move(decoded.snapshot);
}

void check_snapshot_refusal(const PageSnapshot& snapshot, const char* code) {
    REQUIRE(snapshot.blueprint_text);
    REQUIRE(snapshot.pieces.size() == 1);
    const SnapshotPiece& piece = snapshot.pieces.front();
    CHECK(piece.name == "uv_field");
    CHECK(piece.version == 1);
    CHECK(piece.error.code == code);
    CHECK(piece.manifest.empty());
    CHECK(piece.files.empty());
}

}  // namespace
