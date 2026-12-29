// A refused attachment must leave the current offscreen frame available.
#include <caliper/embed.hpp>

#include "embed_support.h"

#include <doctest/doctest.h>

TEST_CASE("embed/offscreen: a second canvas cannot replace the rendered frame") {
    caliper::embed::CoreOptions options;
    options.data_dir = fresh_scratch_dir("core_attachment").string();
    caliper::embed::Core core(options);

    // Different dimensions and scales distinguish the two requests.
    if (!core.attach_offscreen(128, 96, 2.0f)) {
        handle_no_gpu(core.last_error());
        return;
    }
    core.frame();
    REQUIRE_FALSE(core.attach_offscreen(96, 128));
    CHECK_FALSE(core.last_error().empty());
    CHECK(core.is_offscreen());
    CHECK(core.canvas_width() == 128);
    CHECK(core.canvas_height() == 96);
    CHECK(core.content_scale() == 2.0f);

    const auto image = core.read_pixels();
    REQUIRE_FALSE(image.empty());
    CHECK(image.width == 128);
    CHECK(image.height == 96);
}
