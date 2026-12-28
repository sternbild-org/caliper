#include "app/builder/save_prompt_view.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("save prompt view: the name dialog takes the place of the question") {
    HeadlessLandingUi ui;
    caliper_builder::SaveQuestion question;
    question.name = "Loss";
    ui.frame([&] {
        CHECK_FALSE(caliper_host::draw_save_prompt(question));
        CHECK(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
    });
    question.state = caliper_builder::SaveQuestion::State::naming;
    ui.frame([&] {
        CHECK_FALSE(caliper_host::draw_save_prompt(question));
        CHECK_FALSE(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
    });
}
