// A failed scene backend must return its refusal before the draw reads the session.
#include "runtime/blueprint_runtime/blueprint_scene_shot.h"

#include <doctest/doctest.h>

TEST_CASE("a failed scene backend returns its reason without a session read") {
    using namespace caliper_host;
    auto open = [](auto*, auto**, auto**, std::string* why) {
        *why = "unavailable";
        return false;
    };
    std::string why;
    const auto shot = draw_entity_scene(open, {}, {}, 640, 400, SceneShotMode::check, {}, why);
    CHECK(shot.error == SceneShotError::setup);
    CHECK(why == "unavailable");
    CHECK(shot.rgba.empty());
}
