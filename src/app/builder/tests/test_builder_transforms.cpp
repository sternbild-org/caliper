// The clamp note describes only an accepted change.
#include "app/builder/builder_transforms.h"

#include <doctest/doctest.h>

TEST_CASE("A refused slice edit leaves no clamp note" * doctest::test_suite("components")) {
    caliper_host::BuilderTransforms transforms;
    caliper_builder::blueprint::Transform step;
    step.op = caliper_builder::blueprint::TransformOp::slice;
    step.axis = {0};
    caliper_host::PaneShape shape;
    shape.known = true;
    shape.dims = {4};
    CHECK_FALSE(transforms.set_index(step, {shape}, 0, 9, [](const auto&) { return false; }));
    CHECK(transforms.note().empty());
    CHECK(transforms.set_index(step, {shape}, 0, 9, [](const auto& edit) { return edit.at("index") == 3; }));
    CHECK_FALSE(transforms.note().empty());
    CHECK(transforms.note_step() == 0);
}
