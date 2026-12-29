// A confirmation in the modal dialog reaches the pane once.
#include "app/builder/builder_piece_dialog_draw.h"

#include "runtime/ui/control_press.h"
#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The piece dialog reports a removal when the button is clicked" * doctest::test_suite("components")) {
    using namespace caliper_host;
    HeadlessLandingUi ui;
    BuilderPieceDialog dialog;
    dialog.select({{"name", "Plot"}, {"version", 1}, {"from", "workspace"}});
    dialog.choose(PieceAction::remove);
    float width = 0;
    bool open = true;
    int confirmations = 0;
    const auto item = [&](const std::string& name) {
        if (name == "piece:confirm-remove") width = ImGui::GetItemRectSize().x;
    };
    auto draw = [&] {
        ImGui::Begin("Pieces");
        if (piece_dialog_draw::draw(dialog, open, false, item, [&] { ++confirmations; }))
            piece_dialog_draw::finish(dialog.action(), {}, false, item);
        ImGui::End();
        open = false;
    };
    ui.frame(draw);
    REQUIRE(width > 0);
    CHECK(confirmations == 0);
    caliper_ui::ControlPress press;
    press.offer("piece:confirm-remove");
    ui.frame(draw);
    REQUIRE(press.finish());
    CHECK(confirmations == 1);
    ui.frame(draw);   // The open dialog must not repeat the confirmation.
    CHECK(confirmations == 1);
}
