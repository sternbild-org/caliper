// A click must not become a drag when the pointer stays still.
#include "app/builder/builder_canvas_input.h"

#include <doctest/doctest.h>

TEST_CASE("A press can start a drag or end as a click" * doctest::test_suite("components")) {
    using namespace caliper_host;
    BuilderCanvasInput input;
    DragPayload payload;
    payload.kind = DragPayload::Kind::panel;
    payload.panel = "plot";
    input.press(payload, 0, 0);
    input.move_press(true, 6, 0, 1);
    CHECK(input.dragging().kind == DragPayload::Kind::none);
    input.move_press(true, 7, 0, 1);
    CHECK(input.dragging().panel == "plot");
    CHECK(input.cancel());
    CHECK_FALSE(input.cancel());
    input.press(payload, 0, 0);
    input.move_press(false, 0, 0, 1);
    CHECK_FALSE(input.cancel());
}
