// The check uses the full canvas for a panel outside the layout.
#include "runtime/blueprint_runtime/blueprint_check.h"

#include <doctest/doctest.h>

TEST_CASE("a panel outside the layout uses the full canvas without a tab") {
    caliper_builder::blueprint::Blueprint blueprint;
    const caliper_host::BlueprintCheck check(blueprint, 640, 480, {});
    const auto panel = check.panel_rect("outside");
    CHECK(panel.rect.w == 640);
    CHECK(panel.rect.h == 480);
    CHECK_FALSE(panel.is_tab);
}
