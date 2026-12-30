// Shared Draw Runtime Fixtures
#pragma once

#include "compute/gfx/gfx.h"
#include "compute/gfx/recording_backend.h"
#include "compute/programs/program.h"
#include "compute/programs/sandbox.h"
#include "core/session/event.h"
#include "runtime/draw/draw_runtime.h"
#include "example_draw.h"
#include "example_pieces.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace caliper_test_draw_runtime {

namespace cd = caliper_draw;
namespace cp = caliper_builder::programs;
namespace cs = caliper_builder::blueprint;
namespace ex = caliper_test_pieces;
namespace gfx = caliper_gfx;

inline cd::DrawChecks checks() { return cd::DrawChecks::pieces(); }

// The modes to test: the WGSL as it is (the browser's path), and the translation to MSL with
// caliper-wgsl where the build has it.
inline std::vector<bool> modes() {
    std::vector<bool> m{true};
    if (cp::compiler_available()) m.push_back(false);
    return m;
}

// The recording backend's capabilities with GPU timestamps, as Metal has them.
inline gfx::Caps timed_caps() {
    gfx::Caps c = gfx::RecordingBackend::default_caps();
    c.bits |= gfx::kCapTimestamps;
    return c;
}

struct Host {
    gfx::RecordingBackend gfx;
    cd::HostTarget target;
    explicit Host(std::uint32_t w = 64, std::uint32_t h = 48, const gfx::Caps& caps = gfx::RecordingBackend::default_caps())
        : gfx(caps) {
        gfx::TextureDesc c;
        c.width = w;
        c.height = h;
        c.format = gfx::Format::RGBA8Unorm;
        c.usage = gfx::kRenderTarget | gfx::kSampled;
        target.color = gfx.create_texture(c);
        c.format = gfx::Format::RG32Uint;
        c.usage = gfx::kRenderTarget;
        target.id = gfx.create_texture(c);
        c.format = gfx::Format::Depth32Float;
        target.depth = gfx.create_texture(c);
        target.width = w;
        target.height = h;
    }
};

template <typename T>
cd::ResourceVersion version(const char* id, const std::vector<T>& v, std::int64_t step) {
    cd::ResourceVersion r;
    r.resource = id;
    r.step = step;
    r.count = std::uint32_t(v.size());
    r.bytes = reinterpret_cast<const std::uint8_t*>(v.data());
    r.size = v.size() * sizeof(T);
    return r;
}

inline void give_arcs(cd::DrawRuntime& rt, const ex::ArcResources& res, std::int64_t step) {
    REQUIRE(rt.set_resource(version("heads", res.heads, step)).ok());
    REQUIRE(rt.set_resource(version("arcs", res.arcs, step)).ok());
    REQUIRE(rt.set_resource(version("labels", res.labels, step)).ok());
}

// Records and submits one frame of a runtime; the frames encode() appended.
inline std::vector<gfx::Frame> frame(Host& h, cd::DrawRuntime& rt, const cd::FrameInputs& in = {}) {
    std::vector<gfx::Frame> frames;
    if (!rt.encode(&frames, in, h.target)) return frames;
    std::vector<gfx::Frame> copies = frames;
    for (gfx::Frame& f : copies) {
        const gfx::Serial s = h.gfx.submit(std::move(f));
        CHECK_MESSAGE(s != 0, h.gfx.last_error());
    }
    return frames;
}

inline const gfx::DrawList& list_of(const gfx::Frame& f, std::size_t i) {
    return std::get<gfx::RenderPass>(f.passes()[i]).list;
}

struct Sink final : caliper_builder::EventSink {
    std::vector<caliper_builder::Event> events;
    std::uint64_t push(caliper_builder::Event e) override {
        events.push_back(std::move(e));
        return events.size();
    }
};

inline cs::Program instance_of(const char* id, const char* piece, const char* panel) {
    cs::Program p;
    p.id = id;
    cs::PieceRef ref;
    ref.name = piece;
    ref.version = 1;
    ref.from = cs::PieceFrom::workspace;
    p.piece = ref;
    p.panel = std::string(panel);
    return p;
}

}  // namespace caliper_test_draw_runtime
