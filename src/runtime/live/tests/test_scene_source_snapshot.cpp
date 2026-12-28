// A borrowed source is valid only for the panel frame that supplied it.
#include "runtime/live/scene_source_snapshot.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace caliper_live_views {

TEST_CASE("borrowed entities prevent a new snapshot until the next panel frame") {
    SceneSourceSnapshot sources;
    sources.begin_frame();
    const auto retained = sources.snapshot_sources("left", {});
    REQUIRE(retained);
    sources.use_source_snapshot(retained);
    CHECK(sources.snapshot_sources("right", {}) == retained);

    sources.add_borrowed(std::vector<caliper::BoundSource>(1));
    CHECK(sources.frame_states(false).empty());
    CHECK(sources.frame_states(true).size() == 1);
    CHECK_FALSE(sources.snapshot_sources("left", {}));

    sources.begin_frame();
    CHECK(sources.frame_states(true).empty());
    const auto next = sources.snapshot_sources("right", {});
    REQUIRE(next);
    CHECK(next != retained);
}

}  // namespace caliper_live_views
