// A replay uses the recorded commands without a second charge to the frame budget.
#include "runtime/interface_engine/ui_canvas_path.h"

#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

#include <string>

TEST_CASE("a projected path charges its commands once until reset") {
    using namespace caliper_ui;
    UiCanvasPath path;
    test::Backend backend;
    UiCanvasPath::RecordedPathCmd move;
    move.x0 = 2;
    move.y0 = 3;
    std::string error;
    REQUIRE(path.add(nullptr, backend, move, UiCoordSpace::Pixels, true, &error));
    CHECK(path.bytes() == sizeof(move));
    REQUIRE(path.materialize(nullptr, backend, UiCoordSpace::Plot, {}, true, &error));
    CHECK(path.bytes() == sizeof(move));
    CHECK(path.explicit_space() == UiCoordSpace::Plot);
    path.reset();
    CHECK(path.bytes() == 0);
    CHECK_FALSE(path.explicit_space().has_value());
    CHECK_FALSE(path.center().has_value());
}
