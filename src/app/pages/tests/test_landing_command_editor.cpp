// Exercise the command field with the same headless input as the start screen.
#include "app/pages/landing_command_editor.h"

#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>

TEST_CASE("a project open clears the active command and reloads its edit buffer") {
    HeadlessLandingUi ui;
    LandingCommandEditor editor;
    auto draw = [&] {
        ImGui::Begin("Command");
        editor.draw("Search Projects", 320.0f);
        ImGui::End();
    };
    ui.frame(draw);
    editor.request_focus();
    ui.frame(draw);
    ui.frame(draw);
    REQUIRE(editor.active());
    ui.type("a command longer than the initial buffer", draw);
    REQUIRE(editor.text() == "a command longer than the initial buffer");
    editor.clear_after_open();
    ui.frame(draw);
    CHECK(editor.text().empty());
    ui.type("next", draw);
    CHECK(editor.text() == "next");
    editor.cancel();
    CHECK_FALSE(editor.active());
    CHECK(editor.text().empty());
}
