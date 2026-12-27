// A rejected frame must release its highlight callbacks before the next frame.
#include "runtime/live/viewport_key_masks.h"

#include "runtime/interface_engine/ui_pick_value.h"
#include "runtime/interface_engine/ui_render_owner.h"

#include <doctest/doctest.h>

#include <memory>

TEST_CASE("a mask rollback releases only the highlight callbacks of the rejected frame") {
    caliper_ui::UiPieceRenderOwner frame(nullptr, 1);
    caliper_live_views::ViewportKeyMasks masks;
    const auto track = [&](int index) {
        auto item = std::make_shared<int>(index);
        masks.track_key_highlight("points", caliper_ui::UiPickKey::from_int(index),
                                  [item](bool, bool) {});
        return std::weak_ptr<int>(item);
    };
    const auto retained = track(1);
    REQUIRE(masks.begin_key_mask_frame());
    const auto rejected = track(2);
    CHECK_FALSE(rejected.expired());
    masks.finish_key_mask_frame(false, [] {});
    CHECK(rejected.expired());
    CHECK_FALSE(retained.expired());
    masks.retire_piece();
    CHECK(retained.expired());
}
