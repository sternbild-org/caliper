// Only the row with an open prompt reserves space for it.
#include "app/builder/builder_inspector.h"

#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The inspector draws the prompt below its anchor" * doctest::test_suite("components")) {
    using namespace caliper_host;
    HeadlessLandingUi ui;
    BuilderInspector inspector;
    BuilderInspector::WidgetHooks hooks;
    std::vector<std::string> drawn;
    hooks.height = [](const std::string& anchor, float) { return anchor == "prop:title" ? 40.0f : 0.0f; };
    hooks.draw = [&](const std::string& anchor, const BlueprintRect& rect) {
        drawn.push_back(anchor);
        CHECK(rect.x == 12.0f);
        CHECK(rect.w == 180.0f);
        CHECK(rect.h == 40.0f);
    };
    inspector.set_hooks(std::move(hooks));
    ui.frame([&] {
        ImGui::Begin("Inspector");
        inspector.widget_under("prop:id", 12, 180);
        inspector.widget_under("prop:title", 12, 180);
        ImGui::End();
    });
    REQUIRE(drawn.size() == 1);
    CHECK(drawn.front() == "prop:title");
}
