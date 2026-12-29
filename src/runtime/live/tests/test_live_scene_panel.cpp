// A pending click owns the next pick result, even if the pointer moves.
#include "runtime/live/live_scene_panel.h"

#include <doctest/doctest.h>

namespace caliper_live_views {

TEST_CASE("a scene hover cannot replace an outstanding click") {
    ScenePanel panel;
    panel.click(true);
    CHECK_FALSE(panel.begin_hover({1, 2}, 0.0));
    CHECK(panel.finish_pick());
    CHECK(panel.begin_hover({1, 2}, 0.0));
    CHECK_FALSE(panel.finish_pick());
}

}  // namespace caliper_live_views
