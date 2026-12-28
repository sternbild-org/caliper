// Draw Program Installation and Limits

#include "compute/gfx/gfx.h"
#include "compute/programs/piece.h"
#include "compute/programs/pieces.h"
#include "compute/programs/sandbox.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/draw/draw_runtime_impl.h"
#include "support/gfx/draw_runtime_fixtures.h"
#include "support/gfx/example_pieces.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace cd = caliper_draw;
namespace cp = caliper_builder::programs;
namespace cs = caliper_builder::blueprint;
namespace ex = caliper_test_pieces;
namespace gfx = caliper_gfx;

using caliper_test_draw_runtime::Host;
using caliper_test_draw_runtime::checks;
using caliper_test_draw_runtime::give_arcs;
using caliper_test_draw_runtime::version;

TEST_CASE("the checks run before anything is made") {
    Host h;
    const std::size_t before = h.gfx.ops().size();
    cd::DrawChecks refusing = checks();
    refusing.manifest = [](const cs::Piece&) {
        cp::Verdict v;
        v.code = cp::kPieceBadManifest;
        v.message = "refused";
        return v;
    };
    cd::DrawRuntime rt(h.gfx, true, refusing);
    const cp::Verdict v = rt.install(ex::ring_arcs(), {}, 1);
    CHECK(v.code == cp::kPieceBadManifest);
    CHECK(rt.status().state == cd::DrawState::refused);
    CHECK(h.gfx.ops().size() == before);   // no buffer, texture, program or pipeline

    cd::DrawRuntime pinned(h.gfx, true, checks());
    cs::Piece p = ex::ring_arcs();
    p.hash = "sha256:" + std::string(64, '0');
    CHECK(pinned.install(p, {}, 1).code == cp::kPieceHashMismatch);
    CHECK(h.gfx.ops().size() == before);

    cd::DrawRuntime pick_offscreen(h.gfx, true, checks());
    p = ex::ring_arcs();
    p.draw->passes[1].pick = true;
    const cp::Verdict off = pick_offscreen.install(p, {}, 1);
    CHECK(off.code == cp::kProgramBadPass);
    CHECK(off.where == "draw.passes[1].pick");
    CHECK(h.gfx.ops().size() == before);
}

TEST_CASE("a pass that does not compile is refused with its file and line" * doctest::skip(!cp::compiler_available())) {
    Host h;
    cd::DrawRuntime rt(h.gfx, false, checks());
    cs::Piece p = ex::attention_field();
    p.files["draw.wgsl"] += "\nfn broken( {\n";
    const cp::Verdict v = rt.install(p, {}, 1);
    CHECK(v.code == cp::kProgramCompileFailed);
    CHECK(v.where == "draw.passes[0]");
    CHECK(v.message.find("draw.wgsl line") != std::string::npos);
    CHECK(rt.status().state == cd::DrawState::refused);
}

TEST_CASE("draw memory over draw.memory_mb stops the program and names the object") {
    SUBCASE("a draw buffer at the install") {
        Host h;
        cs::Piece p = ex::attention_field();
        p.draw->memory_mb = 1;
        cs::DrawBuffer big;
        big.id = "big";
        big.layout = ex::element("vec4<f32>");
        big.count = 1u << 17;   // 2 MiB
        p.draw->buffers = {big};
        cd::DrawRuntime rt(h.gfx, true, checks());
        const cp::Verdict v = rt.install(p, {}, 1);
        CHECK(v.code == cp::kProgramDrawOverMemory);
        CHECK(v.where == "draw.buffers[0]");
        CHECK(rt.status().state == cd::DrawState::stopped);
    }
    SUBCASE("a resource that grows") {
        Host h;
        cs::Piece p = ex::attention_field();
        p.draw->memory_mb = 1;
        p.resources[0].count = 1u << 20;
        cd::DrawRuntime rt(h.gfx, true, checks());
        REQUIRE(rt.install(p, {}, 1).ok());
        const std::vector<float> big(1u << 19, 0.5f);   // 2 MiB
        const cp::Verdict v = rt.set_resource(version("pattern", big, 1));
        CHECK(v.code == cp::kProgramDrawOverMemory);
        CHECK(v.where == "resources[pattern]");
        CHECK(rt.status().state == cd::DrawState::stopped);
    }
    SUBCASE("a target at the panel's size") {
        Host h(1024, 1024);
        cs::Piece p = ex::ring_arcs();
        p.draw->memory_mb = 1;
        p.draw->targets[0].scale = 1.0f;   // 4 MiB at 1,024 by 1,024
        cd::DrawRuntime rt(h.gfx, true, checks());
        REQUIRE(rt.install(p, {}, 1).ok());
        give_arcs(rt, ex::arc_resources(), 1);
        std::vector<gfx::Frame> frames;
        CHECK(!rt.encode(&frames, {}, h.target));
        CHECK(rt.status().error.code == cp::kProgramDrawOverMemory);
        CHECK(rt.status().error.where == "draw.targets[0]");
    }
}

TEST_CASE("decode reads a PROGRAM's declaration and checks the hash against the pin") {
    const cs::Piece field = ex::attention_field();
    const cd::DrawChecks c = checks();
    const cs::Piece hashed = field;
    const std::string pin = c.hash(hashed);
    const std::string manifest = R"({"name": "attention_field", "version": 1,
        "description": "The attention pattern of one head of a two-layer model, as a field with contour lines",
        "imports": ["colormap@1"],
        "inputs": [{"name": "attn0", "kind": "tensor", "rank_min": 4, "rank_max": 4},
                   {"name": "attn1", "kind": "tensor", "rank_min": 4, "rank_max": 4}],
        "params": [{"name": "layer", "type": "i32", "min": 0, "max": 1},
                   {"name": "head", "type": "i32", "min": 0, "max": 3},
                   {"name": "gain", "default": 1.0, "min": 0.1, "max": 10.0}],
        "resources": [{"id": "pattern", "kind": "buffer", "element": "f32", "count": 8192}],
        "derive": {"passes": [{"entry": "copy_rows", "workgroups": [16, 1, 1], "writes": ["pattern"]}]},
        "draw": {"camera": "none", "passes": [{"kind": "render", "fragment": "field"}]}})";
    const std::string decl = R"({"id": "head_pattern", "panel": "pattern",
        "piece": {"name": "attention_field", "version": 1, "hash": ")" + pin + R"("},
        "bind": {"attn0": "live:blocks.0.attn.weights.act"}, "manifest": )" + manifest + "}";
    cs::Piece piece;
    cd::Instance instance;
    const cp::Verdict v = cd::DrawRuntime::decode(decl, ex::kFieldCommon, ex::kFieldDraw, &piece, &instance, c,
                                                      ex::kFieldDerive);
    REQUIRE_MESSAGE(v.ok(), v.message);
    CHECK(instance.program == "head_pattern");
    CHECK(instance.panel == "pattern");
    CHECK(instance.bind.at("attn0") == "live:blocks.0.attn.weights.act");
    CHECK(piece.name == "attention_field");
    CHECK(piece.params == field.params);
    CHECK(piece.resources == field.resources);
    CHECK(piece.derive == field.derive);
    CHECK(piece.draw == field.draw);
    CHECK(piece.hash == pin);
    CHECK(instance.from == cs::PieceFrom::workspace);   // a pin without its origin keeps the guards

    // The pin's origin reaches the instance, and an origin that is none of the three is refused.
    auto with_from = [&](const char* from) {
        std::string d = decl;
        const std::string key = R"("hash": ")" + pin + R"(")";
        d.replace(d.find(key), key.size(), key + R"(, "from": ")" + from + R"(")");
        return d;
    };
    for (const auto& [name, from] : {std::pair<const char*, cs::PieceFrom>{"library", cs::PieceFrom::library},
                                     {"workspace", cs::PieceFrom::workspace},
                                     {"inline", cs::PieceFrom::inline_piece}}) {
        CAPTURE(name);
        cs::Piece decoded;
        cd::Instance origin;
        REQUIRE(cd::DrawRuntime::decode(with_from(name), ex::kFieldCommon, ex::kFieldDraw, &decoded, &origin, c,
                                        ex::kFieldDerive)
                    .ok());
        CHECK(origin.from == from);
    }
    cs::Piece refused;
    cd::Instance unknown;
    CHECK(cd::DrawRuntime::decode(with_from("elsewhere"), ex::kFieldCommon, ex::kFieldDraw, &refused, &unknown, c,
                                  ex::kFieldDerive)
              .code == cp::kPieceBadManifest);

    // Sections with the imports resolved give back the author's files.
    const cp::Resolved r = ex::resolve(hashed);
    const std::string common = r.lib_text + r.files.at("common.wgsl");
    cs::Piece again;
    REQUIRE(cd::DrawRuntime::decode(decl, common, r.files.at("draw.wgsl"), &again, &instance, c,
                                    r.files.at("derive.wgsl"))
                .ok());
    CHECK(again.files == piece.files);

    // Another file, or a broken declaration, is refused.
    std::string changed = ex::kFieldDraw;
    changed += "// changed\n";
    CHECK(cd::DrawRuntime::decode(decl, ex::kFieldCommon, changed, &piece, &instance, c, ex::kFieldDerive).code ==
          cp::kPieceHashMismatch);
    CHECK(cd::DrawRuntime::decode(decl, ex::kFieldCommon, ex::kFieldDraw, &piece, &instance, c).code ==
          cp::kPieceHashMismatch);   // without derive.wgsl the pin's hash cannot hold
    CHECK(cd::DrawRuntime::decode("{", "", "", &piece, &instance, c).code == cp::kPieceBadManifest);
    CHECK(cd::DrawRuntime::decode(R"({"id": "x", "manifest": {"name": 3}})", "", "", &piece, &instance, c).code ==
          cp::kPieceBadManifest);

    // The decoded piece installs and draws.
    Host h;
    cd::DrawRuntime rt(h.gfx, true, c);
    const cp::Verdict installed = rt.install(again, instance, 3);
    REQUIRE_MESSAGE(installed.ok(), installed.message);
}

TEST_CASE("decode reads the sample of the canonical manifest that the app sends") {
    cs::Piece field = ex::attention_field();
    field.sample["attn0"] = cs::SampleInput{"sample/attn0.bin", {1, 4, 32, 32}};
    field.sample["attn1"] = cs::SampleInput{"sample/attn1.bin", {1, 4, 32, 32}};
    const cd::DrawChecks c = checks();
    const std::string pin = c.hash(field);
    const std::string manifest = cp::canonical_manifest(field);
    REQUIRE(manifest.find(R"("sample":[{)") != std::string::npos);   // an array of {input, shape}
    auto declaration = [&](const std::string& m) {
        return R"({"id": "head_pattern", "panel": "pattern",
            "piece": {"name": "attention_field", "version": 1, "hash": ")" + pin + R"("}, "manifest": )" + m + "}";
    };
    cs::Piece piece;
    cd::Instance instance;
    const cp::Verdict v = cd::DrawRuntime::decode(declaration(manifest), ex::kFieldCommon, ex::kFieldDraw, &piece,
                                                  &instance, c, ex::kFieldDerive);
    REQUIRE_MESSAGE(v.ok(), v.message);
    CHECK(piece.sample == field.sample);
    CHECK(piece.hash == pin);

    // A sample in another form, or a broken one, is refused.
    for (const std::string& bad : {std::string(R"({"name": "f", "version": 1, "sample": {"x": {"shape": [1]}}})"),
                                   std::string(R"({"name": "f", "version": 1, "sample": [{"input": "x"}]})"),
                                   std::string(R"({"name": "f", "version": 1, "sample": [{"input": "x", "shape": [-1]}]})"),
                                   std::string(R"({"name": "f", "version": 1, "sample": [{"shape": [1]}]})")})
        CHECK(cd::DrawRuntime::decode(declaration(bad), ex::kFieldCommon, ex::kFieldDraw, &piece, &instance, c,
                                      ex::kFieldDerive)
                  .code == cp::kPieceBadManifest);
}

TEST_CASE("remove releases the program and returns to waiting") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    REQUIRE(rt.install(ex::ring_arcs(), {}, 1).ok());
    rt.remove();
    CHECK(rt.status().state == cd::DrawState::waiting);
    CHECK(rt.internals().passes.empty());
    CHECK(!rt.pick(0));
    CHECK(rt.labels().empty());
}
