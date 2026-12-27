// Exercise text input in a headless pane. The session and ImGui context
// belong to the test thread. Each draw must use the current diagnostics.
#include "app/builder/builder_pane.h"
#include "app/builder/session_builder_port.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/ui/control_press.h"

#include "blueprint_test_workspace.h"
#include "support/headless_landing_ui.h"

#include <doctest/doctest.h>

using namespace caliper_host;

TEST_CASE("A valid edit clears the draft error, gutter mark and tooltip on the edit frame") {
    HeadlessLandingUi ui;
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("draft-error"), {});
    REQUIRE_MESSAGE(opened.error.ok(), opened.error.message);
    blueprint_test::ok(*opened.session, "blueprint.new");
    BuilderPane pane(std::make_unique<SessionBuilderPort>(*opened.session));
    pane.set_build_mode(true);
    pane.set_text_open(true);
    REQUIRE_FALSE(pane.set_draft("caliper_blueprint = 5"));
    REQUIRE(pane.diagnostics().size() == 1);
    REQUIRE(pane.diagnostics().front().line == 1);

    BlueprintTextures textures;
    BlueprintRuntime runtime(textures);
    const auto look = house_blueprint_look();
    const auto draw = [&] {
        const ImRect area(ImVec2(), ImGui::GetIO().DisplaySize);
        ImGui::SetNextWindowPos(area.Min);
        ImGui::SetNextWindowSize(area.GetSize());
        ImGui::Begin("Builder", nullptr, ImGuiWindowFlags_NoDecoration);
        pane.draw(area, runtime, look);
        ImGui::End();
    };
    ui.frame(draw);
    BlueprintRect body;
    REQUIRE(pane.item_rect("text:body", &body));
    // The mark starts at the left edge of the text body. Inspect the draw
    // list because the pane does not register the mark as a control.
    const auto marked = [&] {
        for (const auto* window : ui.ctx->Windows) {
            if (!window->Active) continue;
            for (const auto& vertex : window->DrawList->VtxBuffer) {
                if (vertex.col == look.plate_hover && vertex.pos.x == body.x &&
                    vertex.pos.y >= body.y && vertex.pos.y < body.bottom()) return true;
            }
        }
        return false;
    };
    const auto tooltip = [&] {
        for (const auto* window : ui.ctx->Windows)
            if (window->Active && (window->Flags & ImGuiWindowFlags_Tooltip)) return true;
        return false;
    };
    // Keep the pointer over the first line as the keyboard replaces the draft.
    ImGui::GetIO().AddMousePosEvent(body.x + 1, body.y + look.mono_size);
    caliper_ui::ControlPress press;
    press.offer("text:body");
    ui.frame(draw);
    REQUIRE(press.finish());
    REQUIRE(marked());
    REQUIRE(tooltip());

    ui.ctx->InputTextState.SelectAll();
    ui.type("caliper_blueprint = 4", draw);
    REQUIRE(pane.text() == "caliper_blueprint = 4");
    REQUIRE(pane.diagnostics().empty());
    CHECK_FALSE(marked());
    CHECK_FALSE(tooltip());
}
