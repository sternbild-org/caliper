// Check the source leases that each frame keeps while its textures are in use.
#include "runtime/interface_engine/ui_image_texture_pool.h"

#include <doctest/doctest.h>

#include <memory>

TEST_CASE("image leases follow the displayed and pending frames independently") {
    caliper_ui::UiImageTexturePool pool;
    const auto pin = [&](bool keep) {
        auto image = std::make_shared<int>(0);
        pool.begin_frame();
        pool.retain_source_texture(image);
        pool.end_frame(keep, true);
        return std::weak_ptr<int>(image);
    };
    const auto shown = pin(false);
    const auto first_bank = pool.source_texture_bank();
    const auto discarded = pin(true);
    CHECK(pool.source_texture_bank() != first_bank);
    CHECK_FALSE(shown.expired());
    CHECK_FALSE(discarded.expired());
    pool.discard_pending();
    CHECK(discarded.expired());
    CHECK_FALSE(shown.expired());
    const auto next = pin(true);
    pool.promote_pending();
    CHECK(shown.expired());
    CHECK_FALSE(next.expired());
    pool.unpin_all();
    CHECK(next.expired());
}
