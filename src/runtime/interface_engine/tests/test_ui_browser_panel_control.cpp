// Check the lifetime of the control rectangle without a native window.
#include "runtime/interface_engine/ui_browser_panel_control.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("a browser control is visible by name only in its display frame") {
    HeadlessLandingUi surface;
    caliper_ui::UiBrowserPanelControl control;
    surface.frame([&] {
        ImGui::Begin("Browser");
        CHECK_FALSE(control.visible());
        const auto button = control.draw({0, 0}, {300, 100}, {}, false, 12.0);
        CHECK(button.kind == "button");
        CHECK(button.label == "Stop");
        CHECK(button.rect[2] > 0);
        CHECK(control.visible());
        ImGui::End();
    });
    surface.frame([&] {
        ImGui::Begin("Browser");
        CHECK_FALSE(control.visible());
        const auto button = control.draw({0, 0}, {300, 100}, {}, true, 0.0);
        CHECK(button.label == "Restart");
        CHECK(control.visible());
        control.invalidate();
        CHECK_FALSE(control.visible());
        CHECK_FALSE(control.pressed());
        ImGui::End();
    });
}
