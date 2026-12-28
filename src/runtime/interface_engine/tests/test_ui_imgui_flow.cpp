// A nested area must not consume the next item of the parent flow.
#include "runtime/interface_engine/ui_imgui_flow.h"

#include "../../../../tests/support/interface_engine/imgui_frame.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <utility>

namespace {

struct Items {
    caliper_ui::test::ImGuiFrame frame;
    caliper_ui::ImGuiFlow flow;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float line = ImGui::GetCurrentWindow()->InnerRect.Max.x - start.x;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float next = 20.0f + ImGui::GetStyle().ItemSpacing.y;    // from the top of a line to the top of the next one

    // The place where an item of this width draws, from the start of the panel.
    ImVec2 draw(float width) {
        flow.before_item(width);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(width, 20.0f));
        return ImVec2(at.x - start.x, at.y - start.y);
    }
};

void check_place(ImVec2 place, float x, float y) {
    CHECK(place.x == doctest::Approx(x));
    CHECK(place.y == doctest::Approx(y));
}

}  // namespace

TEST_CASE("an item that does not fit beside the item before it starts a new line") {
    Items items;
    const float first = 400.0f, rest = items.line - first - items.gap;
    check_place(items.draw(first), 0.0f, 0.0f);
    items.flow.same_line(0.0f, -1.0f);
    check_place(items.draw(rest), first + items.gap, 0.0f);    // It fills the line exactly.
    items.flow.same_line(0.0f, -1.0f);
    check_place(items.draw(10.0f), 0.0f, items.next);
    items.flow.same_line(0.0f, -1.0f);
    check_place(items.draw(items.line + 50.0f), 0.0f, 2.0f * items.next);    // It stands alone.
    items.flow.same_line(0.0f, -1.0f);
    check_place(items.draw(10.0f), 0.0f, 3.0f * items.next);

    SUBCASE("a second call for the same line keeps the place of the next line") {
        items.flow.same_line(0.0f, 20.0f);
        items.flow.same_line(0.0f, 40.0f);
        check_place(items.draw(items.line), 0.0f, 4.0f * items.next);
    }
    SUBCASE("an item that its piece places itself keeps this place") {
        items.flow.same_line(0.0f, -1.0f);
        ImGui::SetCursorScreenPos(ImVec2(items.start.x + 30.0f, items.start.y + 200.0f));
        check_place(items.draw(items.line), 30.0f, 200.0f);
    }
    SUBCASE("an item without a width keeps its place") {
        items.flow.same_line(0.0f, -1.0f);
        items.flow.before_item();
        CHECK(ImGui::GetCursorScreenPos().x == items.start.x + 10.0f + items.gap);
    }
}

TEST_CASE("an item in a table column fits when it ends before the edge of the column") {
    Items items;
    REQUIRE(ImGui::BeginTable("columns", 2));
    ImGui::TableSetupColumn("narrow", ImGuiTableColumnFlags_WidthFixed, 100.0f);
    ImGui::TableSetupColumn("wide", ImGuiTableColumnFlags_WidthFixed, 200.0f);
    for (const bool same_line : {false, true}) {
        ImGui::TableNextColumn();
        const float top = items.draw(60.0f).y;
        items.flow.same_line(0.0f, -1.0f);
        CHECK((items.draw(60.0f).y == top) == same_line);
    }
    ImGui::EndTable();
}

TEST_CASE("a block beside an item moves to a new line with its first item") {
    Items items;
    items.flow.begin_group(true);
    check_place(items.draw(items.line - 4.0f), 0.0f, 0.0f);
    items.flow.begin_group(false);
    items.flow.begin_group(true);
    const float item = items.line / 2.0f - 40.0f;
    check_place(items.draw(item), 0.0f, items.next);
    check_place(items.draw(item), item + items.gap, items.next);
    check_place(items.draw(item), 0.0f, 2.0f * items.next);
    items.flow.end_group();
    check_place(items.draw(30.0f), 0.0f, 3.0f * items.next);
    items.flow.end_group();
    CHECK(ImGui::GetItemRectSize().x == doctest::Approx(2.0f * item + items.gap));
    items.flow.end_group();
    CHECK(ImGui::GetItemRectSize().x == doctest::Approx(items.line - 4.0f));
    check_place(items.draw(30.0f), 0.0f, 4.0f * items.next);
}

TEST_CASE("the first item fixes the place of a block, and a later item that is wider than the block is cut") {
    Items items;
    items.flow.begin_group(true);
    items.draw(400.0f);
    const float edge = 400.0f + items.gap;
    items.flow.begin_group(false);
    check_place(items.draw(100.0f), edge, 0.0f);
    check_place(items.draw(items.line - edge + 50.0f), edge, items.next);
    items.flow.begin_group(true);
    check_place(items.draw(150.0f), edge, 2.0f * items.next);
    check_place(items.draw(100.0f), edge, 3.0f * items.next);    // A row in a column wraps from the edge of the column.
    items.flow.end_group();
    items.flow.end_group();
    items.flow.end_group();
}

TEST_CASE("an area preserves the pending same line of its parent column") {
    caliper_ui::test::ImGuiFrame frame;
    caliper_ui::ImGuiFlow flow;
    flow.begin_group(false);
    flow.before_item();
    ImGui::TextUnformatted("value");
    flow.same_line(0, -1);
    auto parent = flow.enter_area();
    CHECK(flow.wraps_text(false));
    flow.begin_group(true);
    CHECK_FALSE(flow.wraps_text(false));
    flow.before_item();
    flow.end_group();
    flow.leave_area(std::move(parent));
    CHECK_FALSE(flow.wraps_text(false));
    flow.before_item();
    CHECK(flow.wraps_text(false));
    CHECK_FALSE(flow.wraps_text(true));
    flow.end_group();
}
