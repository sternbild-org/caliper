// A repeated gesture keeps its group until the target changes or the gesture ends.
#include "app/builder/builder_gesture.h"

#include <doctest/doctest.h>

TEST_CASE("Edits within one gesture share a group" * doctest::test_suite("components")) {
    caliper_host::BuilderGesture gesture("pane");
    CHECK(gesture.group() == "pane-1");
    gesture.begin("title");
    const auto group = gesture.group();
    CHECK(group == "pane-2");
    CHECK(gesture.merge_key("name") == "pane.title.name");
    CHECK(gesture.merge_key("").empty());
    gesture.begin("title");
    CHECK(gesture.group() == group);
    gesture.begin("width");
    CHECK(gesture.group() != group);
    gesture.end();
    CHECK(gesture.merge_key("name").empty());
    CHECK(gesture.group() == "pane-4");
}
