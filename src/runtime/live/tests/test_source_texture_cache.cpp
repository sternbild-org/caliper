// A draw list can retain the old texture after its widget changes size.
#include "runtime/live/source_texture_cache.h"

#include "compute/gfx/recording_backend.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include <doctest/doctest.h>

#include <cstdint>

namespace caliper_live_views {

TEST_CASE("a retired texture counts against its panel budget until the draw list releases it") {
    caliper_gfx::RecordingBackend backend;
    SourceTextureCache cache;
    // The budget fits both RGBA images, with no room for another copy.
    const std::uint8_t small[2][2][4] = {};
    const std::uint8_t large[2][3][4] = {};
    const auto budget = sizeof(small) + sizeof(large);
    cache.set_budget(budget);
    caliper_ui::UiSourceImageRequest image;
    image.source.dtype = caliper_ui::UiRawDType::u8;
    int frame = 0;
    auto resolve = [&](const char* widget) {
        // An RGBA upload needs no colormap program.
        return cache.resolve(&backend, nullptr, "panel", widget, image, [&] { return frame; });
    };

    image.source.shape = {2, 2, 4};
    image.source.data = &small[0][0][0];
    image.source.byte_len = sizeof(small);
    auto first = resolve("plot");
    REQUIRE(first.texture.ok());
    image.source.shape = {2, 3, 4};
    image.source.data = &large[0][0][0];
    image.source.byte_len = sizeof(large);
    REQUIRE(resolve("plot").texture.ok());

    ++frame;
    cache.begin_frame();
    CHECK_FALSE(resolve("copy").texture.ok());
    CHECK(cache.guard_exceeded());
    CHECK(cache.memory("panel") == budget);
    first.texture.cache_lease.reset();
    cache.collect(&backend, frame);
    CHECK(cache.memory("panel") == sizeof(large));
    cache.release(&backend);
    CHECK(cache.memory("panel") == 0);
}

}  // namespace caliper_live_views
