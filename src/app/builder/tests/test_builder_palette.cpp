// The palette reports the pressed primitive and the final choice.
#include "app/builder/builder_palette.h"

#include "app/builder/session_builder_port.h"
#include "runtime/interface_engine/luau_checks.h"
#include "runtime/ui/control_press.h"
#include "blueprint_test_workspace.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("A primitive tap reaches the pane once" * doctest::test_suite("components")) {
    using namespace caliper_host;
    HeadlessLandingUi ui;
    auto opened = caliper_builder::Session::open(caliper_ui::luau_checks(), blueprint_test::fresh_dir("palette"));
    REQUIRE(opened.error.ok());
    BuilderPane pane(std::make_unique<SessionBuilderPort>(*opened.session));
    BuilderPane::WidgetHooks hooks;
    const nlohmann::json pieces;
    BuilderPieceCommands commands;
    BuilderCanvasInput input;
    BlueprintLook look;
    const auto metrics = BuilderPaneMetrics::for_text_scale(look.text_scale);
    BuilderItems items;
    BuilderFields fields;
    PanePlan plan;
    std::vector<BuilderPalette::Primitive> chosen;
    BuilderPalette::Actions actions;
    actions.plan = [&](auto) -> const PanePlan& { return plan; };
    actions.press = [&](DragPayload payload, float x, float y) { input.press(std::move(payload), x, y); };
    actions.add = [&](auto p) { if (p) chosen.push_back(*p); };
    BuilderPalette palette{pane, hooks, pieces, commands, input, look, metrics, items, fields, actions};
    auto draw = [&] {
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Palette");
        const auto pos = ImGui::GetCursorScreenPos();
        const auto size = ImGui::GetContentRegionAvail();
        palette.draw_primitives({pos.x, pos.y, size.x, size.y});
        ImGui::End();
    };
    ui.frame(draw);
    const auto first = pane_primitives().front();
    const auto name = std::string("primitive:") + caliper_builder::blueprint::to_string(first);
    const auto* item = items.find(name);
    REQUIRE(item);
    caliper_ui::ControlPress press;
    press.offer(name);
    ui.frame(draw);
    REQUIRE(press.finish());
    REQUIRE(chosen.size() == 1);
    ui.frame(draw);   // An idle draw must not add the primitive again.
    REQUIRE(chosen.size() == 1);
    CHECK(chosen.front() == first);
}
