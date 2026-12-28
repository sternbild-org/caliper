// The font owner prevents a second independent canvas on the same thread.
#include "runtime/blueprint_runtime/blueprint_offscreen_canvas.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"

#include <doctest/doctest.h>

#include <string>

TEST_SUITE("gpu") {
TEST_CASE("a second independent canvas cannot replace the house faces") {
    const auto* canvas = blueprint_test::canvas();
    if (!canvas) return;
    std::string why;
    const auto second = caliper_host::BlueprintOffscreen::create(canvas->width(), canvas->height(), 1.0f, &why);
    CHECK_FALSE(second);
    CHECK(why == "another offscreen canvas holds the house faces; draw with that one");
}
}  // TEST_SUITE("gpu")
