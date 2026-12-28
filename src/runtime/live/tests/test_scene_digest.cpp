// A scene update must address the same entity as the original mark.
#include "runtime/live/scene_digest.h"

#include <doctest/doctest.h>

namespace caliper_live_views {

TEST_CASE("a Luau part uses its name or the FNV-1a digest of the full name") {
    CHECK(luau_part_entity_path("axis.x") == "luau/axis.x");
    CHECK(luau_part_entity_path("a/b") == "luau/id_e620c3190468cf61");
}

}  // namespace caliper_live_views
