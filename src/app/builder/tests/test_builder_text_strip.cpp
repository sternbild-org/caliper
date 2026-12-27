// The read-only strip reports when it uses a scroll request.
#include "app/builder/builder_text_strip.h"

#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The strip consumes a requested line once" * doctest::test_suite("components")) {
    using namespace caliper_host;
    HeadlessLandingUi ui;
    BuilderDraft draft;
    draft.follow(1);
    const std::optional<caliper_builder::OpenBlueprint> open;
    BlueprintLook look;
    const auto metrics = BuilderPaneMetrics::for_text_scale(look.text_scale);
    BuilderItems items;
    BuilderFields fields;
    const BuilderTextStrip strip{draft, open, look, metrics, items, fields};
    const std::string text = "[instrument]\ntitle = \"Plot\"";
    BuilderTextStrip::Actions actions;
    actions.text = [&]() -> const std::string& { return text; };
    int consumed = 0;
    actions.finish_scroll = [&] {
        ++consumed;
        draft.follow(-1);
    };
    auto draw = [&] {
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Text");
        const auto p = ImGui::GetCursorScreenPos();
        strip.draw({p.x, p.y, 500, 220}, actions);
        ImGui::End();
    };
    ui.frame(draw);
    ui.frame(draw);
    CHECK(items.find("text:body"));
    CHECK(consumed == 1);
}
