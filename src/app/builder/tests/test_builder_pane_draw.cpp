// The page rule sees chat only when the pane can draw it.
#include "app/builder/builder_pane_draw.h"

#include <doctest/doctest.h>

TEST_CASE("The pane view passes chat availability to its layout rule" * doctest::test_suite("components")) {
    using namespace caliper_host;
    BuilderPaneView view;
    view.set_layout_rule([](const BuilderPaneLayoutInput& in, float scale) {
        BuilderPaneLayout layout;
        layout.chat = in.chat;
        layout.chat_rect.w = in.area.w * scale;
        return layout;
    });
    BuilderPaneLayoutInput in;
    in.area.w = 120;
    view.set_chat(true, {});
    CHECK_FALSE(view.layout(in, 2).chat);
    float width = 0;
    view.set_chat(true, [&](const BlueprintRect& rect) { width = rect.w; });
    const auto layout = view.layout(in, 2);
    REQUIRE(layout.chat);
    view.draw_chat(layout.chat_rect);
    CHECK(width == 240.0f);
    view.set_chat(false, {});
    CHECK_FALSE(view.layout(in, 2).chat);
}
