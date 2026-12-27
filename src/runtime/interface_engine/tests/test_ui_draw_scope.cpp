// Only a complete frame replaces the hits that a piece can read.
#include "runtime/interface_engine/ui_draw_scope.h"

#include "runtime/interface_engine/ui_gestures.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string>

namespace {

struct CanvasBackend : caliper_ui::test::Backend {
    std::string hit;
    std::string canvas_finish() override { return hit; }
};

}  // namespace

TEST_CASE("a discarded draw leaves the previous canvas hit available to the next frame") {
    using namespace caliper_ui;
    UiDrawScope draw;
    UiGestureStore gestures;
    CanvasBackend backend;
    draw.begin(UiDrawScope::Surface::Canvas, "trace", gestures);
    backend.hit = "first";
    draw.finish_canvas(backend, gestures);
    draw.publish_hits();

    draw.begin(UiDrawScope::Surface::Canvas, "trace", gestures);
    backend.hit = "second";
    draw.finish_canvas(backend, gestures);
    draw.reset_frame();

    draw.begin(UiDrawScope::Surface::Canvas, "trace", gestures);
    CHECK(draw.hit() == "first");
}
