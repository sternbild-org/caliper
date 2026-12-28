// Draw Selection and Replay

#include "compute/gfx/gfx.h"
#include "compute/programs/piece.h"
#include "compute/programs/reflection.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/draw/draw_runtime_impl.h"
#include "runtime/draw/library_pieces.h"
#include "support/gfx/draw_runtime_fixtures.h"
#include "support/gfx/example_pieces.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace cd = caliper_draw;
namespace cp = caliper_builder::programs;
namespace cs = caliper_builder::blueprint;
namespace ex = caliper_test_pieces;
namespace gfx = caliper_gfx;

using caliper_test_draw_runtime::Host;
using caliper_test_draw_runtime::checks;
using caliper_test_draw_runtime::frame;
using caliper_test_draw_runtime::give_arcs;
using caliper_test_draw_runtime::list_of;
using caliper_test_draw_runtime::modes;
using caliper_test_draw_runtime::version;

TEST_CASE("a pick keeps the version of the frame it read, and a version at the same step replaces the copy") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "tower_arcs";
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    ex::ArcResources res = ex::arc_resources();
    // The case reads the arc 1 and the label 1.
    REQUIRE(res.arcs.size() > 1);
    REQUIRE(res.labels.size() > 1);
    give_arcs(rt, res, 1);
    REQUIRE(frame(h, rt).size() == 1);
    const cd::ShownItems first = rt.shown_items();
    REQUIRE(first);
    const float w1 = res.arcs[1].weight;
    // A newer version arrives while a pick of the first frame waits for its readback.
    std::vector<ex::Arc> arcs2 = res.arcs;
    for (ex::Arc& arc : arcs2) arc.weight += 100.0f;
    REQUIRE(rt.set_resource(version("arcs", arcs2, 2)).ok());
    REQUIRE(frame(h, rt).size() == 1);
    auto weight = [](const std::optional<cd::PickedItem>& p) {
        for (const auto& [name, value] : p->fields)
            if (name == "weight") return value;
        return -1.0;
    };
    const std::optional<cd::PickedItem> old = cd::DrawRuntime::pick_shown(1, first);
    REQUIRE(old);
    CHECK(old->step == 1);
    CHECK(weight(old) == w1);
    const std::optional<cd::PickedItem> now = rt.pick(1);
    REQUIRE(now);
    CHECK(now->step == 2);
    CHECK(weight(now) == w1 + 100.0f);
    // A version that replaces another at the same step, as after a fork from the shown step: the
    // pick and the labels read the new bytes.
    std::vector<ex::Arc> arcs3 = res.arcs;
    for (ex::Arc& arc : arcs3) arc.weight += 200.0f;
    std::vector<ex::Label> labels3 = res.labels;
    labels3[0].string = res.labels[1].string;
    labels3[0].position[0] += 1.0f;
    REQUIRE(rt.set_resource(version("arcs", arcs3, 2)).ok());
    REQUIRE(rt.set_resource(version("labels", labels3, 1)).ok());
    REQUIRE(frame(h, rt).size() == 1);
    CHECK(weight(rt.pick(1)) == w1 + 200.0f);
    const std::vector<cd::Label> labels = rt.labels();
    REQUIRE(!labels.empty());
    CHECK(labels[0].position[0] == res.labels[0].position[0] + 1.0f);
    // The pick of the first frame still reads its own version.
    CHECK(weight(cd::DrawRuntime::pick_shown(1, first)) == w1);
    CHECK_FALSE(cd::DrawRuntime::pick_shown(1, cd::ShownItems{}));
}

TEST_CASE("texture instances and scalar item fields use the current texels") {
    for (bool webgpu : modes()) {
        for (const std::string type : {"f32", "i32", "u32"}) {
            CAPTURE(webgpu);
            CAPTURE(type);
            Host h;
            cd::DrawRuntime rt(h.gfx, webgpu, checks());
            cs::Piece p;
            p.name = "scalar_texels";
            p.imports = {"pick@1"};
            cs::Resource pixels;
            pixels.id = "pixels";
            pixels.kind = cs::ResourceKind::texture;
            pixels.format = "r32uint";
            pixels.width = 4;
            pixels.height = 2;
            pixels.layout.fields = {{"sample", type}};
            p.resources = {pixels};
            cs::Draw d;
            d.pick = cs::PickMap{"pixels", {"sample"}};
            cs::DrawPass pass;
            pass.vertex = "sample_vs";
            pass.fragment = "sample_fs";
            pass.vertices = 3;
            pass.instances_of = "pixels";
            pass.pick = true;
            d.passes = {pass};
            p.draw = d;
            p.files["draw.wgsl"] = R"(
@vertex
fn sample_vs(@builtin(vertex_index) v: u32, @builtin(instance_index) i: u32) -> @builtin(position) vec4<f32> {
    return vec4<f32>(f32(v), f32(i), 0.0, 1.0);
}
@fragment
fn sample_fs() -> CaliperPicked {
    var out: CaliperPicked;
    out.color = vec4<f32>(1.0);
    out.id = pick::id(0u);
    return out;
}
)";
            cd::Instance in;
            in.program = p.name;
            const cp::Verdict installed = rt.install(p, in, 3);
            REQUIRE_MESSAGE(installed.ok(), installed.message);
            const std::vector<std::uint32_t> raw = {0xbf400000u, 0x7fc00000u, 65535u, 0xffffffffu};
            cd::ResourceVersion r = version("pixels", raw, 9);
            r.width = r.height = 2;
            r.format = "r32uint";
            REQUIRE(rt.set_resource(r).ok());
            const auto frames = frame(h, rt);
            REQUIRE(frames.size() == 1);
            REQUIRE(list_of(frames[0], 0).records().size == 1);
            CHECK(list_of(frames[0], 0).records()[0].instance_count == 4);
            const auto picked = rt.pick(0);
            REQUIRE(picked.has_value());
            REQUIRE(picked->fields.size() == 1);
            CHECK(picked->fields[0].first == "sample");
            const double want = type == "f32" ? -0.75 : type == "i32" ? double(std::int32_t(raw[0])) : double(raw[0]);
            CHECK(picked->fields[0].second == want);
            const auto nan = rt.pick(1);
            REQUIRE(nan.has_value());
            CHECK(nan->fields.size() == (type == "f32" ? 0u : 1u));
            CHECK_FALSE(rt.pick(4).has_value());
            r.width = r.height = r.count = 0;
            r.bytes = nullptr;
            r.size = 0;
            REQUIRE(rt.set_resource(r).ok());
            CHECK(frame(h, rt).empty());
            CHECK(rt.internals().slots[0].count == 0);
        }
    }
}

TEST_CASE("pick version two shares host masks and leaves their lifetime with the host") {
    for (bool webgpu : modes()) {
        CAPTURE(webgpu);
        Host h;
        cs::Piece p;
        p.name = "key_mask_probe";
        p.imports = {"pick@2"};
        cs::Draw d;
        cs::DrawPass pass;
        pass.fragment = "mask_fs";
        d.passes = {pass};
        p.draw = d;
        p.files["draw.wgsl"] = R"(
@fragment
fn mask_fs() -> @location(0) vec4<f32> {
    return vec4<f32>(f32(pick::selected_count()), select(0.0, 1.0, pick::selected(257u)),
                     select(0.0, 1.0, pick::hovered(257u)), 1.0);
}


)";
        const auto mask = h.gfx.create_buffer({64, gfx::kStorage | gfx::kCopyDst, false, "shared mask"});
        REQUIRE(mask);
        {
            cd::DrawRuntime a(h.gfx, webgpu, checks()), b(h.gfx, webgpu, checks());
            for (auto* rt : {&a, &b}) {
                const auto installed = rt->install(p, {p.name}, 1);
                REQUIRE_MESSAGE(installed.ok(), installed.message);
                REQUIRE_FALSE(frame(h, *rt).empty());
                cd::FrameInputs in;
                in.key_mask = mask;
                const auto prior = h.gfx.last_use(mask);
                REQUIRE_FALSE(frame(h, *rt, in).empty());
                // A frame that reads the host buffer advances its last-use serial.
                CHECK(h.gfx.last_use(mask) > prior);
                REQUIRE_FALSE(frame(h, *rt).empty());
            }
        }
        CHECK(h.gfx.alive(mask));
        h.gfx.release(mask);
    }
}

TEST_CASE("position opt-in dispatches all marks and color replay excludes compute") {
    const auto* builtin = cd::library_piece("points");
    REQUIRE(builtin);
    for (bool webgpu : modes()) {
        for (bool opt_in : {false, true}) {
            CAPTURE(webgpu);
            CAPTURE(opt_in);
            Host h;
            auto piece = *builtin;
            piece.hash.clear();
            if (!opt_in) piece.draw->pick->position.reset();
            cd::DrawRuntime runtime(h.gfx, webgpu, checks());
            const auto installed = runtime.install(piece, {"position_probe"}, 17);
            REQUIRE_MESSAGE(installed.ok(), installed.message);
            CHECK(runtime.supports_region() == opt_in);
            const std::vector<std::uint32_t> points(1000000u * 8u, 0);
            auto resource = version("points", points, 1);
            resource.count = 1000000;
            REQUIRE(runtime.set_resource(resource).ok());
            const auto mask = h.gfx.create_buffer({125016, gfx::kStorage | gfx::kCopyDst, false, "million keys"});
            REQUIRE(mask);
            cd::FrameInputs input;
            input.key_mask = mask;
            REQUIRE_FALSE(frame(h, runtime, input).empty());
            CHECK(runtime.pick_capacity() == 1000000);
            gfx::Frame region;
            CHECK(runtime.encode_region(&region, 2, {}, {{0, 0}, {64, 0}, {32, 48}}) == opt_in);
            if (opt_in) {
                REQUIRE(region.passes().size == 1);
                CHECK(h.gfx.submit(std::move(region)) != 0);
            }
            gfx::Frame color;
            runtime.encode_color(&color);
            REQUIRE(color.passes().size > 0);
            for (const auto& pass : color.passes()) CHECK(std::holds_alternative<gfx::RenderPass>(pass));
            h.gfx.release(mask);
        }
    }
}
