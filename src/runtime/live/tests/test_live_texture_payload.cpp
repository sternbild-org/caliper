// The frame thread can read borrowed samples only while the tensor view retains
// the matching slot. This case needs no renderer or device.
#include "runtime/live/live_texture_payload.h"
#include "runtime/live/slot_view.h"
#include "runtime/embed/embed_core.h"

#include <doctest/doctest.h>

TEST_CASE("live texture hover loses access when the tensor view releases its slot") {
    caliper_live_views::TexturePayload texture;
    caliper_embed_views::TensorView view;
    view.slot = std::make_shared<caliper_live::SlotImage>();
    const uint8_t rgba[] = {9, 8, 7, 6};
    texture.adopt_slot(view.slot.get(), rgba);
    REQUIRE(texture.pixels(view) == rgba);
    std::weak_ptr<caliper_live::SlotImage> slot = view.slot;
    view.slot.reset();
    CHECK(slot.expired());
    CHECK(texture.pixels(view) == nullptr);
}
