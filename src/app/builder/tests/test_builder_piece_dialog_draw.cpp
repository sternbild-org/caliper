// A confirmation in the modal dialog reaches the pane once.
#include "app/builder/builder_piece_dialog_draw.h"

#include "../../../../tests/support/headless_landing_ui.h"

#include <doctest/doctest.h>

TEST_CASE("The piece dialog reports a removal when the button is clicked" * doctest::test_suite("components")) {
    using namespace caliper_host;
    HeadlessLandingUi ui;
    BuilderPieceDialog dialog;
    dialog.select({{"name", "Plot"}, {"version", 1}, {"from", "workspace"}});
    dialog.choose(PieceAction::remove);
    float rect[4]{};
    bool open = true;
    int confirmations = 0;
    const auto item = [&](const std::string& name) {
        if (name != "piece:confirm-remove") return;
        const auto pos = ImGui::GetItemRectMin();
        const auto size = ImGui::GetItemRectSize();
        rect[0] = pos.x;
        rect[1] = pos.y;
        rect[2] = size.x;
        rect[3] = size.y;
    };
    auto draw = [&] {
        ImGui::Begin("Pieces");
        if (piece_dialog_draw::draw(dialog, open, false, item, [&] { ++confirmations; }))
            piece_dialog_draw::finish(dialog.action(), {}, false, item);
        ImGui::End();
        open = false;
    };
    ui.frame(draw);
    ui.frame(draw);
    REQUIRE(rect[2] > 0);
    CHECK(confirmations == 0);
    ui.click_center(rect, draw);
    CHECK(confirmations == 1);
}
