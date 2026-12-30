#include "app/pages/landing_controls.h"

#include "app/pages/landing_observations.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>

TEST_CASE("Landing controls distinguish the visible part of a button from its full bounds") {
    HeadlessLandingUi ui;
    LandingObservations observations;
    ui.frame([&] {
        ImGui::SetNextWindowSize(ImVec2(300, 200));
        ImGui::Begin("Controls");
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushClipRect(at, ImVec2(at.x + 40, at.y + 40), true);
        ImGui::Button("Project", ImVec2(100, 30));
        landing_controls::remember_item(observations, "visible");
        landing_controls::remember_rect(observations, "full");
        ImGui::PopClipRect();
        ImGui::End();
    });
    float visible[4], full[4];
    REQUIRE(observations.item_rect("visible", visible));
    REQUIRE(observations.item_rect("full", full));
    CHECK(visible[2] == 40);
    CHECK(full[2] == 100);
    CHECK(visible[3] == full[3]);
}
