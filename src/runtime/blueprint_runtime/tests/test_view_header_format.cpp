// The panel header requests freshness data through the installed hook.

#include "runtime/blueprint_runtime/view_header_format.h"

#include <doctest/doctest.h>

#include <optional>
#include <string_view>

using namespace caliper_alive;

TEST_CASE("view_header_format: freshness hook defaults to nullopt and routes cleanly") {
    set_panel_header_freshness_fn(nullptr);
    CHECK_FALSE(query_panel_header_freshness("class_projection").has_value());

    set_panel_header_freshness_fn([](std::string_view panel_id) -> std::optional<PanelHeaderFreshness> {
        if (panel_id != "class_projection") return std::nullopt;
        return PanelHeaderFreshness{"step 90", "updated 12 s ago", true};
    });
    const auto hit = query_panel_header_freshness("class_projection");
    REQUIRE(hit.has_value());
    CHECK(hit->step_text == "step 90");
    CHECK(hit->age_text == "updated 12 s ago");
    CHECK(hit->is_behind);
    CHECK_FALSE(query_panel_header_freshness("other_panel").has_value());
    set_panel_header_freshness_fn(nullptr);
}
