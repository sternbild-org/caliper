// The review control belongs to the panel context, even when a piece uses the same name.
#include "runtime/interface_engine/ui_foreign_review_card.h"
#include "runtime/ui/control_press.h"
#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>

TEST_CASE("a review card accepts a panel press and ignores a press from the piece context") {
    using namespace caliper_ui;
    UiForeignReviewInfo info;
    info.program_id = "sample";
    info.allow_approve = true;
    const auto draw = [&] {
        return draw_ui_foreign_review_card({80, 100}, {590, 440}, info, {}, "main");
    };

    ControlPress press;
    SUBCASE("the piece offers a control with the approval name") {
        test::ImGuiFrame piece;
        press.offer("ui:main:Approve_piece");
        test::ImGuiFrame panel;
        const auto result = draw();
        CHECK_FALSE(result.approved);
        CHECK_FALSE(press.finish());
        REQUIRE(result.widgets.size() == 1);
        CHECK(result.widgets.front().label == "Approve piece");
    }
    SUBCASE("the panel offers the approval control") {
        test::ImGuiFrame panel;
        press.offer("foreign_approve:main");
        const auto result = draw();
        CHECK(result.approved);
        CHECK(press.finish());
        REQUIRE(result.widgets.size() == 1);
        CHECK(result.widgets.front().rect[2] > 0);
        CHECK(result.widgets.front().rect[3] > 0);
    }
    SUBCASE("a read-only card has no approval control") {
        test::ImGuiFrame panel;
        info.allow_approve = false;
        press.offer("foreign_approve:main");
        const auto result = draw();
        CHECK_FALSE(result.approved);
        CHECK_FALSE(press.finish());
        CHECK(result.widgets.empty());
    }
}
