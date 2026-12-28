// Draw Passes and Resource Versions

#include "compute/gfx/gfx.h"
#include "compute/gfx/recording_backend.h"
#include "compute/programs/piece.h"
#include "compute/programs/pieces.h"
#include "compute/programs/sandbox.h"
#include "runtime/draw/draw_runtime.h"
#include "runtime/draw/draw_runtime_impl.h"
#include "support/gfx/draw_runtime_fixtures.h"
#include "support/gfx/example_pieces.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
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
using caliper_test_draw_runtime::timed_caps;
using caliper_test_draw_runtime::version;

namespace {

// The draw records in the render passes of frames, and the sum of their instance counts.
std::pair<std::uint32_t, std::uint64_t> recorded(const std::vector<gfx::Frame>& frames) {
    std::uint32_t draws = 0;
    std::uint64_t instances = 0;
    for (const gfx::Frame& f : frames)
        for (const gfx::Pass& p : f.passes())
            if (const auto* r = std::get_if<gfx::RenderPass>(&p))
                for (const gfx::DrawRecord& d : r->list.records()) {
                    ++draws;
                    instances += d.instance_count;
                }
    return {draws, instances};
}

// A draw-only piece with the optional buffer input `values`: a full-screen pass that shows its
// count, then one bar for each value.
cs::Piece optional_bars() {
    cs::Piece p;
    p.name = "bars";
    cs::PieceInput in;
    in.name = "values";
    in.kind = cs::InputKind::buffer;
    in.layout.element = "f32";
    in.optional = true;
    p.inputs = {in};
    cs::Draw d;
    d.camera = cs::CameraMode::none;
    cs::DrawPass back;
    back.fragment = "back_fs";
    cs::DrawPass bars;
    bars.vertex = "bar_vs";
    bars.fragment = "bar_fs";
    bars.instances_of = "values";
    bars.vertices = 6;
    d.passes = {back, bars};
    p.draw = d;
    p.files = {{"draw.wgsl", R"(@fragment
fn back_fs(in: CaliperFullscreen) -> @location(0) vec4<f32> {
    return vec4<f32>(f32(counts.values), in.uv, 1.0);
}
@vertex
fn bar_vs(@builtin(vertex_index) v: u32, @builtin(instance_index) i: u32) -> @builtin(position) vec4<f32> {
    return vec4<f32>(values[i], f32(v) * 0.1, 0.0, 1.0);
}
@fragment
fn bar_fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }
)"}};
    return p;
}

// A draw-only piece that draws the points of `pts` through the indices of `idx`.
cs::Piece indexed_points() {
    cs::Piece p;
    p.name = "indexed";
    cs::PieceInput pts;
    pts.name = "pts";
    pts.kind = cs::InputKind::buffer;
    pts.layout.element = "vec4<f32>";
    cs::PieceInput idx = pts;
    idx.name = "idx";
    idx.layout.element = "u32";
    p.inputs = {pts, idx};
    cs::Draw d;
    d.camera = cs::CameraMode::none;
    cs::DrawPass tri;
    tri.vertex = "tri_vs";
    tri.fragment = "tri_fs";
    tri.indices = "idx";
    tri.instances = 2;
    d.passes = {tri};
    p.draw = d;
    p.files = {{"draw.wgsl", R"(@vertex
fn tri_vs(@builtin(vertex_index) v: u32) -> @builtin(position) vec4<f32> { return pts[v]; }
@fragment
fn tri_fs() -> @location(0) vec4<f32> { return vec4<f32>(1.0); }
)"}};
    return p;
}

// A texture of r8unorm of at most 8 by 4 texels and 20 texels, an r32uint texture, and a buffer of u16
// elements, which one full-screen pass reads: textureLoad of each texture and the checked accessor.
cs::Piece textured() {
    cs::Piece p;
    p.name = "textured";
    cs::Resource grey;
    grey.id = "grey";
    grey.kind = cs::ResourceKind::texture;
    grey.format = "r8unorm";
    grey.width = 8;
    grey.height = 4;
    grey.texels = 20;
    cs::Resource ids = grey;
    ids.id = "ids";
    ids.format = "r32uint";
    ids.texels.reset();
    cs::Resource depth;
    depth.id = "depth";
    depth.layout.element = "u16";
    depth.count = 5;
    p.resources = {grey, ids, depth};
    cs::Draw d;
    d.camera = cs::CameraMode::none;
    cs::DrawPass full;
    full.fragment = "full_fs";
    d.passes = {full};
    p.draw = d;
    p.files = {{"draw.wgsl", R"(@fragment
fn full_fs(in: CaliperFullscreen) -> @location(0) vec4<f32> {
    let g = textureLoad(grey, vec2<i32>(0, 0), 0).r;
    let k = textureLoad(ids, vec2<i32>(0, 0), 0).r;
    return vec4<f32>(g, f32(k), f32(depth_at(4u)), f32(counts.grey + counts.depth));
}
)"}};
    return p;
}

}  // namespace

TEST_CASE("draw parameter upload handles empty input and stops on buffer failure") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    const cs::Piece piece = ex::attention_field();
    REQUIRE(rt.install(piece, {}, 1).ok());
    REQUIRE(rt.set_resource(version("pattern", std::vector<float>{1}, 7)).ok());
    cd::FrameInputs in;
    REQUIRE(frame(h, rt, in).size() == 1);
    CHECK(rt.status().frames == 1);
    h.gfx.release(rt.internals().params);
    std::vector<gfx::Frame> frames;
    CHECK(!rt.encode(&frames, in, h.target));
    CHECK(frames.empty());
    CHECK(rt.status().state == cd::DrawState::stopped);
    CHECK(rt.status().error.code == cp::kProgramLayerRefused);
    CHECK(rt.status().error.where == "params");
}

TEST_CASE("the field installs, waits for its resource, then draws one full-screen triangle") {
    for (bool webgpu : modes()) {
        CAPTURE(webgpu);
        Host h;
        cd::DrawRuntime rt(h.gfx, webgpu, checks());
        CHECK(rt.status().state == cd::DrawState::waiting);
        cd::Instance in;
        in.program = "head_pattern";
        in.panel = "pattern";
        const cp::Verdict v = rt.install(ex::attention_field(), in, 7);
        REQUIRE_MESSAGE(v.ok(), v.message);
        CHECK(rt.status().state == cd::DrawState::compiled);
        CHECK(rt.camera() == cs::CameraMode::none);
        std::vector<gfx::Frame> none;
        CHECK(!rt.encode(&none, {}, h.target));   // no version of `pattern` yet

        const std::vector<float> pattern = ex::field_pattern();
        REQUIRE(rt.set_resource(version("pattern", pattern, 40)).ok());
        const std::vector<gfx::Frame> frames = frame(h, rt);
        REQUIRE(frames.size() == 1);
        REQUIRE(frames[0].passes().size == 1);
        const gfx::DrawList& list = list_of(frames[0], 0);
        CHECK(list.target().color == h.target.color);
        CHECK(!list.target().id);
        CHECK(!list.target().clear);
        REQUIRE(list.records().size == 1);
        CHECK(list.records()[0].count == 3);
        CHECK(list.records()[0].instance_count == 1);
        CHECK(rt.status().state == cd::DrawState::running);
        CHECK(rt.status().resource_step == 40);
    }
}

TEST_CASE("the arcs record the instanced pass with its ID, the glow target and the bloom, in order") {
    for (bool webgpu : modes()) {
        CAPTURE(webgpu);
        Host h;
        cd::DrawRuntime rt(h.gfx, webgpu, checks());
        cd::Instance in;
        in.program = "tower_arcs";
        REQUIRE(rt.install(ex::ring_arcs(), in, 9).ok());
        const ex::ArcResources res = ex::arc_resources();
        REQUIRE_FALSE(res.arcs.empty());
        give_arcs(rt, res, 100);
        const std::vector<gfx::Frame> frames = frame(h, rt);
        REQUIRE(frames.size() == 1);
        REQUIRE(frames[0].passes().size == 3);
        const gfx::DrawList& arcs = list_of(frames[0], 0);
        CHECK(arcs.target().color == h.target.color);
        CHECK(arcs.target().id == h.target.id);
        CHECK(arcs.target().depth == h.target.depth);
        CHECK(arcs.records()[0].instance_count == res.arcs.size());
        CHECK(arcs.records()[0].count == 64);
        CHECK(arcs.records()[0].pick_id == 9);
        const gfx::DrawList& glow = list_of(frames[0], 1);
        const auto& m = rt.internals();
        REQUIRE(m.targets.size() == 1);
        CHECK(glow.target().color == m.targets[0].tex);
        CHECK(glow.target().clear);
        CHECK(m.targets[0].width == 32);
        CHECK(m.targets[0].height == 24);
        const gfx::DrawList& bloom = list_of(frames[0], 2);
        CHECK(bloom.target().color == h.target.color);
        CHECK(!bloom.target().id);
        CHECK(bloom.records()[0].count == 3);

        // The view of the frame: its pick id and the frame counters.
        std::vector<std::uint8_t> view = h.gfx.buffer_bytes(m.view);
        REQUIRE(view.size() >= cp::kViewBytes);
        std::uint32_t frame_x = 0, frame_y = 0, pick = 0;
        std::memcpy(&frame_x, view.data() + 272, 4);
        std::memcpy(&frame_y, view.data() + 276, 4);
        std::memcpy(&pick, view.data() + 280, 4);
        CHECK(frame_x == 0);
        CHECK(frame_y == 1);
        CHECK(pick == 9);
        frame(h, rt);
        view = h.gfx.buffer_bytes(m.view);
        std::memcpy(&frame_x, view.data() + 272, 4);
        std::memcpy(&frame_y, view.data() + 276, 4);
        CHECK(frame_x == 1);
        CHECK(frame_y == 0);
    }
}

TEST_CASE("a pass whose instance count is zero is skipped, and its target is still cleared") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    REQUIRE(rt.install(ex::ring_arcs(), {}, 1).ok());
    const auto res = std::make_shared<const ex::ArcResources>(ex::arc_resources());
    auto arcs = version("arcs", res->arcs, 4);
    arcs.owner = res;
    REQUIRE(rt.set_resource(version("heads", res->heads, 4)).ok());
    REQUIRE(rt.set_resource(version("labels", res->labels, 4)).ok());
    REQUIRE(rt.set_resource(arcs).ok());
    REQUIRE(rt.set_resource(version("arcs", std::vector<ex::Arc>{}, 5)).ok());
    const std::vector<gfx::Frame> frames = frame(h, rt);
    INFO(rt.status().error.message);
    REQUIRE(frames.size() == 1);
    REQUIRE(frames[0].passes().size == 2);
    CHECK(list_of(frames[0], 0).records().size == 0);   // the glow target's clear
    CHECK(list_of(frames[0], 0).target().clear);
    CHECK(list_of(frames[0], 1).records().size == 1);   // the bloom
    REQUIRE(rt.set_resource(arcs).ok());
    const auto restored = frame(h, rt);
    REQUIRE(restored.size() == 1);
    REQUIRE(list_of(restored[0], 0).records().size == 1);
    CHECK(list_of(restored[0], 0).records()[0].instance_count == res->arcs.size());
}

TEST_CASE("the draw counts are the records of the last encode, offscreen passes too, and 0 after an early return") {
    Host h(64, 48, timed_caps());
    h.gfx.set_auto_complete(false);
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "arcs";
    REQUIRE(rt.install(ex::ring_arcs(), a, 1).ok());
    CHECK(rt.status().draws == 0);
    ex::ArcResources res = ex::arc_resources();
    give_arcs(rt, res, 1);
    // The arcs into the host target, their glow into the offscreen target, and the bloom.
    std::vector<gfx::Frame> frames = frame(h, rt);
    REQUIRE(frames.size() == 1);
    CHECK(recorded(frames) == std::pair<std::uint32_t, std::uint64_t>(3, 2 * res.arcs.size() + 1));
    CHECK(rt.status().draws == 3);
    CHECK(rt.status().instances == 2 * res.arcs.size() + 1);
    // A late frame: the next encode returns early and puts nothing into the view.
    rt.frame_pending(1500.0);
    REQUIRE(rt.late());
    CHECK(frame(h, rt).empty());
    CHECK(rt.status().draws == 0);
    CHECK(rt.status().instances == 0);
    CHECK(rt.status().frames == 1);
    rt.frame_done(2.0, 1600.0);
    frames = frame(h, rt);
    REQUIRE(frames.size() == 1);
    CHECK(rt.status().draws == 3);
    CHECK(rt.status().instances == recorded(frames).second);
    // No arcs: their two passes are skipped, the glow target's clear is no record, the bloom draws.
    res.arcs.clear();
    give_arcs(rt, res, 2);
    frames = frame(h, rt);
    REQUIRE(frames.size() == 1);
    CHECK(recorded(frames) == std::pair<std::uint32_t, std::uint64_t>(1, 1));
    CHECK(rt.status().draws == 1);
    CHECK(rt.status().instances == 1);
}

TEST_CASE("an optional buffer input left unbound has the count 0, and its passes run without a version") {
    for (bool webgpu : modes()) {
        CAPTURE(webgpu);
        Host h;
        cd::DrawRuntime rt(h.gfx, webgpu, checks());
        cd::Instance unbound;
        unbound.program = "bars";
        const cp::Verdict v = rt.install(optional_bars(), unbound, 3);
        REQUIRE_MESSAGE(v.ok(), v.message);
        const std::vector<gfx::Frame> frames = frame(h, rt);   // no version to wait for
        REQUIRE(frames.size() == 1);
        auto records = [](const gfx::Frame& f) {
            std::vector<gfx::DrawRecord> all;
            for (std::size_t i = 0; i < f.passes().size; ++i)
                if (const auto* rp = std::get_if<gfx::RenderPass>(&f.passes()[i]))
                    for (std::size_t k = 0; k < rp->list.records().size; ++k) all.push_back(rp->list.records()[k]);
            return all;
        };
        CHECK(records(frames[0]).size() == 1);   // the full-screen pass; the bars have 0 instances
        const std::vector<std::uint8_t> counts = h.gfx.buffer_bytes(rt.internals().counts);
        std::uint32_t n = 99;
        REQUIRE(counts.size() >= sizeof n);
        std::memcpy(&n, counts.data(), sizeof n);
        CHECK(n == 0u);
        const std::vector<float> values{0.5f, -0.5f};
        const cp::Verdict r = rt.set_resource(version("values", values, 1));
        CHECK(r.code == cp::kProgramUnknownResource);

        // Bound, the same input waits for its version, as any buffer input does.
        Host h2;
        cd::DrawRuntime bound(h2.gfx, webgpu, checks());
        cd::Instance with = unbound;
        with.bind["values"] = "program:source/values";
        REQUIRE(bound.install(optional_bars(), with, 4).ok());
        std::vector<gfx::Frame> none;
        CHECK(!bound.encode(&none, {}, h2.target));
        REQUIRE(bound.set_resource(version("values", values, 1)).ok());
        const std::vector<gfx::Frame> drawn = frame(h2, bound);
        REQUIRE(drawn.size() == 1);
        const std::vector<gfx::DrawRecord> both = records(drawn[0]);
        REQUIRE(both.size() == 2);
        CHECK(both[1].instance_count == 2);
    }
}

TEST_CASE("an indexed pass draws the valid indices of its version as an index buffer, each instance") {
    for (bool webgpu : modes()) {
        CAPTURE(webgpu);
        Host h;
        cd::DrawRuntime rt(h.gfx, webgpu, checks());
        cd::Instance in;
        in.program = "indexed";
        in.bind = {{"pts", "program:src/pts"}, {"idx", "program:src/idx"}};
        const cp::Verdict v = rt.install(indexed_points(), in, 5);
        REQUIRE_MESSAGE(v.ok(), v.message);
        const std::vector<std::array<float, 4>> pts{{0, 0, 0, 1}, {1, 0, 0, 1}, {0, 1, 0, 1}, {1, 1, 0, 1}};
        REQUIRE(rt.set_resource(version("pts", pts, 2)).ok());
        const std::vector<std::uint32_t> idx{0, 1, 2, 2, 1, 3, 3, 1, 7};   // 7 is past the four points
        REQUIRE(rt.set_resource(version("idx", idx, 2)).ok());
        std::vector<gfx::Frame> frames = frame(h, rt);
        REQUIRE(frames.size() == 1);
        const gfx::DrawList& list = list_of(frames[0], 0);
        REQUIRE(list.records().size == 1);
        const gfx::DrawRecord& r = list.records()[0];
        CHECK(r.index_buffer);
        CHECK(r.count == 9);
        CHECK(r.instance_count == 2);
        // A version without indices skips the pass.
        const std::vector<std::uint32_t> none;
        REQUIRE(rt.set_resource(version("idx", none, 3)).ok());
        frames = frame(h, rt);
        CHECK(frames.empty());
        // A version over the buffer's first capacity grows it, still with the index usage.
        std::vector<std::uint32_t> many(3000, 1u);
        REQUIRE(rt.set_resource(version("idx", many, 4)).ok());
        frames = frame(h, rt);
        REQUIRE(frames.size() == 1);
        CHECK(list_of(frames[0], 0).records()[0].count == 3000);
    }
}

TEST_CASE("a texture takes the size and format of each version within its largest, and a narrow buffer its count") {
    for (bool webgpu : modes()) {
        CAPTURE(webgpu);
        Host h;
        cd::DrawRuntime rt(h.gfx, webgpu, checks());
        cd::Instance in;
        in.program = "textured";
        const cp::Verdict v = rt.install(textured(), in, 3);
        REQUIRE_MESSAGE(v.ok(), v.message);
        // A 5 by 3 grey version: 15 texels in 4 words. The texture takes its size.
        std::vector<std::uint8_t> g(16, 7);
        cd::ResourceVersion grey;
        grey.resource = "grey";
        grey.step = 1;
        grey.width = 5;
        grey.height = 3;
        grey.format = "r8unorm";
        grey.count = 4;
        grey.bytes = g.data();
        grey.size = g.size();
        const cp::Verdict gv = rt.set_resource(grey);
        REQUIRE_MESSAGE(gv.ok(), gv.message);
        const auto& slot = rt.internals().slots[0];
        CHECK(slot.tex_width == 5);
        CHECK(slot.tex_height == 3);
        CHECK(slot.count == 15);   // the texels, as `counts` gives them
        // An r32uint version of 2 by 2, and 5 u16 elements in 3 words.
        const std::vector<std::uint32_t> k{1, 2, 3, 4};
        cd::ResourceVersion ids = version("ids", k, 1);
        ids.width = ids.height = 2;
        ids.format = "r32uint";
        REQUIRE(rt.set_resource(ids).ok());
        const std::vector<std::uint32_t> words{0x00020001u, 0x00040003u, 0x00000005u};
        cd::ResourceVersion depth = version("depth", words, 1);
        depth.elements = 5;
        REQUIRE(rt.set_resource(depth).ok());
        CHECK(rt.internals().slots[2].count == 5);
        CHECK(frame(h, rt).size() == 1);

        // Refusals, each before anything is written: another format, a side past the largest, more
        // texels than declared, words that do not match the size, and a narrow count that disagrees.
        const std::size_t before = h.gfx.count(gfx::RecordingBackend::OpKind::WriteTexture);
        cd::ResourceVersion bad = grey;
        bad.format = "";   // rgba8unorm
        CHECK(rt.set_resource(bad).code == cp::kProgramBadResource);
        bad = grey;
        bad.width = 9;
        CHECK(rt.set_resource(bad).code == cp::kProgramResourceTooLarge);
        bad = grey;
        bad.width = 7;   // 21 texels, above the 20 of texels
        bad.count = 6;
        bad.size = 24;
        std::vector<std::uint8_t> g24(24, 1);
        bad.bytes = g24.data();
        CHECK(rt.set_resource(bad).code == cp::kProgramResourceTooLarge);
        bad = grey;
        bad.count = 5;   // 15 texels fill 4 words
        CHECK(rt.set_resource(bad).code == cp::kProgramBadResource);
        bad = grey;
        bad.height = 0;
        CHECK(rt.set_resource(bad).code == cp::kProgramResourceTooLarge);
        CHECK(h.gfx.count(gfx::RecordingBackend::OpKind::WriteTexture) == before);
        cd::ResourceVersion d2 = depth;
        d2.elements = 7;   // 7 u16 elements fill 4 words
        CHECK(rt.set_resource(d2).code == cp::kProgramResourceTooLarge);
        d2.elements = 4;   // 4 elements fill 2 words, and the version has 3
        CHECK(rt.set_resource(d2).code == cp::kProgramBadResource);
        d2.elements.reset();
        CHECK(rt.set_resource(d2).code == cp::kProgramBadResource);
        cd::ResourceVersion sized = depth;
        sized.width = 1;
        CHECK(rt.set_resource(sized).code == cp::kProgramBadResource);
        // A version without texels keeps the texture and gives the count 0.
        cd::ResourceVersion none;
        none.resource = "grey";
        none.step = 2;
        none.format = "";   // RESOURCE gives a format only with a size
        REQUIRE(rt.set_resource(none).ok());
        CHECK(rt.internals().slots[0].count == 0);
        // The same size again reuses the texture; another size makes a new one.
        const std::size_t made = h.gfx.count(gfx::RecordingBackend::OpKind::Create, gfx::HandleKind::Texture);
        grey.step = 3;
        REQUIRE(rt.set_resource(grey).ok());
        CHECK(h.gfx.count(gfx::RecordingBackend::OpKind::Create, gfx::HandleKind::Texture) == made);
        std::vector<std::uint8_t> g8(8, 9);
        grey.width = 2;
        grey.height = 4;
        grey.count = 2;
        grey.bytes = g8.data();
        grey.size = g8.size();
        REQUIRE(rt.set_resource(grey).ok());
        CHECK(h.gfx.count(gfx::RecordingBackend::OpKind::Create, gfx::HandleKind::Texture) == made + 1);
        CHECK(frame(h, rt).size() == 1);
    }
}

TEST_CASE("a version is held to its resource's layout and count") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    REQUIRE(rt.install(ex::ring_arcs(), {}, 1).ok());
    std::vector<float> too_many(9, 0.0f);
    CHECK(rt.set_resource(version("heads", too_many, 1)).code == cp::kProgramResourceTooLarge);
    cd::ResourceVersion odd = version("heads", std::vector<float>(4, 0.0f), 1);
    odd.size = 12;
    CHECK(rt.set_resource(odd).code == cp::kProgramBadResource);
    CHECK(rt.set_resource(version("nothing", too_many, 1)).code == cp::kProgramUnknownResource);
    // A larger version grows the resource's buffer and binds it again.
    const ex::ArcResources res = ex::arc_resources();
    give_arcs(rt, res, 1);
    CHECK(rt.internals().slots[1].capacity >= res.arcs.size() * sizeof(ex::Arc));
    CHECK(frame(h, rt).size() == 1);
}

TEST_CASE("the reset rules zero the draw buffers at a new epoch, a cursor move or a new version") {
    Host h;
    cs::Piece p = ex::ring_arcs();
    cs::DrawBuffer trail, age, fixed;
    trail.id = "trail";
    trail.layout = ex::element("f32");
    trail.count = 16;
    trail.reset = cs::BufferReset::cursor;
    age.id = "age";
    age.layout = ex::element("u32");
    age.count = 16;
    age.reset = cs::BufferReset::resource;
    fixed.id = "fixed";
    fixed.layout = ex::element("u32");
    fixed.count = 16;
    p.draw->buffers = {trail, age, fixed};
    cd::DrawRuntime rt(h.gfx, true, checks());
    REQUIRE(rt.install(p, {}, 1).ok());
    const ex::ArcResources res = ex::arc_resources();
    give_arcs(rt, res, 10);
    const auto& m = rt.internals();
    auto fill = [&] {
        const std::vector<std::uint8_t> ones(64, 1);
        for (const auto& b : m.buffers) h.gfx.write_buffer(b.buffer, 0, ones.data(), ones.size());
    };
    auto zeroed = [&](std::size_t i) {
        const std::vector<std::uint8_t> bytes = h.gfx.buffer_bytes(m.buffers[i].buffer);
        return bytes[0] == 0 && bytes[63] == 0;
    };
    cd::FrameInputs in;
    frame(h, rt, in);
    fill();
    frame(h, rt, in);
    CHECK(!zeroed(0));
    CHECK(!zeroed(1));
    CHECK(!zeroed(2));

    in.cursor_moved = true;
    frame(h, rt, in);
    CHECK(zeroed(0));
    CHECK(!zeroed(1));
    CHECK(!zeroed(2));
    in.cursor_moved = false;

    fill();
    give_arcs(rt, res, 20);   // a new version of the resources
    frame(h, rt, in);
    CHECK(!zeroed(0));
    CHECK(zeroed(1));
    CHECK(!zeroed(2));

    fill();
    frame(h, rt, in);   // a parameter or nothing changed: nothing returns to zero
    CHECK(!zeroed(0));
    CHECK(!zeroed(1));

    in.epoch = 1;       // a new attachment or epoch
    frame(h, rt, in);
    CHECK(zeroed(0));
    CHECK(zeroed(1));
    CHECK(zeroed(2));
}

TEST_CASE("an index version with no elements is an empty draw, and the next version with elements draws in the next frame") {
    Host h;
    cd::DrawRuntime rt(h.gfx, true, checks());
    cd::Instance a;
    a.program = "indexed";
    REQUIRE(rt.install(indexed_points(), a, 9).ok());
    const std::vector<std::array<float, 4>> pts{{0, 0, 0, 1}, {1, 0, 0, 1}, {0, 1, 0, 1}};
    REQUIRE(rt.set_resource(version("pts", pts, 1)).ok());
    REQUIRE(rt.set_resource(version("idx", std::vector<std::uint32_t>{}, 1)).ok());
    // The only pass into the host target is skipped: no frame, and thus no pending one to be late.
    CHECK(frame(h, rt).empty());
    CHECK(rt.status().state == cd::DrawState::compiled);
    CHECK(rt.status().frames == 0);
    CHECK(rt.internals().expected.empty());
    REQUIRE(rt.set_resource(version("idx", std::vector<std::uint32_t>{0, 1, 2}, 2)).ok());
    std::vector<gfx::Frame> drawn = frame(h, rt);
    REQUIRE(drawn.size() == 1);
    REQUIRE(list_of(drawn[0], 0).records().size == 1);
    CHECK(list_of(drawn[0], 0).records()[0].count == 3);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().frames == 1);
    CHECK(rt.status().draws == 1);
    CHECK(rt.status().instances == recorded(drawn).second);
    // Empty again in a running program, then elements again; the empty encode draws nothing, and
    // the status names the empty version's step as the shown one.
    REQUIRE(rt.set_resource(version("idx", std::vector<std::uint32_t>{}, 3)).ok());
    CHECK(frame(h, rt).empty());
    CHECK(rt.status().resource_step == 3);
    CHECK(rt.status().state == cd::DrawState::running);
    CHECK(rt.status().frames == 1);
    CHECK(rt.status().draws == 0);
    CHECK(rt.status().instances == 0);
    CHECK_FALSE(rt.late());
    REQUIRE(rt.set_resource(version("idx", std::vector<std::uint32_t>{2, 1, 0}, 4)).ok());
    drawn = frame(h, rt);
    REQUIRE(drawn.size() == 1);
    CHECK(rt.status().frames == 2);
    CHECK(rt.status().resource_step == 4);
    CHECK(rt.status().draws == 1);
    CHECK(rt.status().instances == recorded(drawn).second);
}
