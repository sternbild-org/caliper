// Replay accepts gesture aliases and leaves an unknown key unbound.
#include "runtime/blueprint_runtime/blueprint_replay.h"

#include <doctest/doctest.h>

TEST_CASE("replay resolves gesture keys and aliases") {
    using caliper_host::parse_gesture_key;
    CHECK(parse_gesture_key("EsC") == ImGuiKey_Escape);
    CHECK(parse_gesture_key(" ") == ImGuiKey_Space);
    CHECK(parse_gesture_key("4") == ImGuiKey_4);
    CHECK(parse_gesture_key("unknown") == ImGuiKey_None);
}
