// Key Mask Lifetime

#include "compute/gfx/gfx.h"
#include "compute/gfx/recording_backend.h"
#include "runtime/draw/key_mask.h"
#include "runtime/interface_engine/pick_mask.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>

namespace cd = caliper_draw;
namespace gfx = caliper_gfx;

TEST_CASE("native mask snapshots fence CPU writes after the last GPU use") {
    gfx::RecordingBackend backend;
    backend.set_auto_complete(false);
    cd::KeyMasks masks(backend, nullptr);
    auto* space = masks.ensure("keys", 21);
    REQUIRE(space);
    const auto previous = backend.submit(gfx::Frame{});
    caliper_pick::MaskSnapshot copy;
    copy.capacity = 21;
    copy.count = 1;
    copy.bits = {1u << 20};
    masks.mirror("keys", copy, 1, 1);
    masks.readback(1);
    REQUIRE_FALSE(backend.submitted().empty());
    const auto fence = backend.submitted().back().serial;
    // Backend submission serials increase for each submitted frame.
    CHECK(fence > previous);
    CHECK(backend.completed(fence));
    REQUIRE(masks.snapshot("keys"));
    CHECK(masks.snapshot("keys")->selected(20));
    CHECK(masks.snapshot("keys")->version == masks.version());
}

TEST_CASE("mask buffers retire after their last view releases its token") {
    gfx::RecordingBackend backend;
    cd::KeyMasks masks(backend, nullptr);
    auto* shared = masks.ensure("shared", 21);
    REQUIRE(shared);
    const auto buffer = shared->buffer;
    auto first = shared->consumer, second = shared->consumer;
    first.reset();
    for (std::uint64_t frame = 1; frame < 64; ++frame) {
        masks.poll(frame);
        REQUIRE(masks.ensure(std::to_string(frame), 21));
        // KeyMasks retains an unused space for one complete frame for new consumers.
        if (frame > 2) CHECK(masks.spaces().count(std::to_string(frame - 2)) == 0);
        CHECK(backend.alive(buffer));
    }
    second.reset();
    masks.poll(65);
    CHECK(masks.spaces().empty());
    CHECK_FALSE(backend.alive(buffer));
}
