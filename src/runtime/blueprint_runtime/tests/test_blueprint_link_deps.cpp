// A replay checks a named area only when its data changes.
#include "runtime/blueprint_runtime/blueprint_link_deps.h"

#include <doctest/doctest.h>

TEST_CASE("a state update affects only the area that reads that state") {
    using Kind = caliper_builder::InputKey::Kind;
    const auto deps = caliper_host::area_link_deps({}, "plot", {{caliper_ui::UiLinkReadKind::state, "scale"}});
    CHECK(caliper_host::panel_depends_on_mutated(deps, {{Kind::state, "scale"}}, {}, {}, {}));
    CHECK_FALSE(caliper_host::panel_depends_on_mutated(deps, {{Kind::control, "scale"}}, {}, {}, {}));
}
