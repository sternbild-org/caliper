// The backend closes the canvas before a widget, and a disabled block restores the style.
#include "runtime/interface_engine/ui_imgui_internal.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_pick_value.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"
#include "../../../../tests/support/interface_engine/imgui_frame.h"
#include "../../../../tests/support/interface_engine/piece_display.h"
#include "../../../../tests/support/interface_engine/test_tooltip_output.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <set>
#include <string>
#include <string_view>
#include <vector>

using caliper_ui::test::ImGuiErrorCounter;
using caliper_ui::test::PieceDisplay;

TEST_CASE("a widget closes the canvas and leaves its last mark for one read") {
    using namespace caliper_ui;
    test::ImGuiFrame frame;
    // ImGui uses the window bounds of the previous frame for hover.
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::End();
    ImGui::EndFrame();
    ImGui::GetIO().AddMousePosEvent(origin.x + 10, origin.y + 10);
    ImGui::NewFrame();
    ImGui::Begin("piece");

    const UiLookColors look;
    std::vector<UiWidgetRect> widgets;
    ImGuiUiBackend ui(look, {}, ImGui::GetIO().DisplaySize, widgets);
    REQUIRE(ui.canvas_begin("plot", 40, 24).hovered);
    REQUIRE(ui.active_surface_draw_list() != nullptr);
    ui.record_canvas_mark_hit_and_highlight(UiPickKey::from_int(7), "rows", false, true, true);
    ui.button("Next", 60, 24);
    CHECK(ui.active_surface_draw_list() == nullptr);
    CHECK(ui.canvas_finish().empty());
    REQUIRE(widgets.size() == 2);
    CHECK(widgets[0].label == "plot");
    CHECK(widgets[1].label == "Next");
    const auto pick = ui.consume_last_mark_pick();
    REQUIRE(pick.hover_pick.has_value());
    CHECK(pick.hover_pick->index == 7);
    CHECK(pick.hover_pick->space == "rows");
    CHECK_FALSE(ui.consume_last_mark_pick().hover_pick.has_value());
}

namespace {

struct DisabledDraw {
    std::set<ImU32> colors;     // every vertex colour that the frame drew
    bool tooltip = false;       // a tooltip window was active
    bool tooltip_replayed = false;
    bool error_card = false;
    int imgui_errors = 0;
    bool stacks_restored = false;
};

// One piece with a disabled button, drawn for three frames with the pointer on the button when `hover`.
// Dear ImGui finds the hovered item from the last frame and measures a new tooltip for one frame,
// thus three frames paint the hover reason.
DisabledDraw draw_disabled_button(const std::string& src, bool control_chrome, bool hover) {
    DisabledDraw out;
    PieceDisplay imgui;
    ImGuiErrorCounter errors;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    const float alpha = g.Style.DisabledAlpha;
    caliper_ui::UiPanelHost host;
    host.set_piece("disabled_tokens", "sha256:disabled_tokens", src);
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    const ImGuiContext* producer = nullptr;
    for (int frame = 0; frame < 3; ++frame) {
        if (hover) ImGui::GetIO().AddMousePosEvent(60.0f, 14.0f);
        imgui.new_frame();
        const int colors_before = g.ColorStack.Size, vars_before = g.StyleVarStack.Size;
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(400, 60));
        ImGui::Begin("##disabled_tokens", nullptr, ImGuiWindowFlags_NoDecoration);
        caliper_ui::UiFrameInput in;
        in.width = 400.0f;
        in.height = 30.0f;
        in.flush_padding = true;
        in.control_chrome = control_chrome;
        // The first draw creates the producer with empty stacks and copies the destination style.
        const int producer_colors_before = producer ? producer->ColorStack.Size : 0;
        const int producer_vars_before = producer ? producer->StyleVarStack.Size : 0;
        const caliper_ui::UiPanelDrawOutput drawn = host.draw(ImVec2(0, 0), ImVec2(400, 30), in, look);
        out.error_card = drawn.error_card;
        out.tooltip = false;
        {
            caliper_ui::UiPieceContextScope piece(host);
            producer = ImGui::GetCurrentContext();
            CAPTURE(frame);
            CAPTURE(control_chrome);
            CHECK(producer->ColorStack.Size == producer_colors_before);
            CHECK(producer->StyleVarStack.Size == producer_vars_before);
            CHECK(producer->Style.DisabledAlpha == alpha);
            for (const auto* window : producer->Windows)
                if (window->Active && std::string_view(window->Name).rfind("##Tooltip", 0) == 0)
                    out.tooltip = true;
        }
        ImGui::End();
        out.stacks_restored = g.ColorStack.Size == colors_before && g.StyleVarStack.Size == vars_before &&
                              g.Style.DisabledAlpha == alpha;
        ImGui::Render();
        out.colors.clear();
        out.tooltip_replayed = false;
        for (const auto* list : ImGui::GetDrawData()->CmdLists) {
            if (list->_OwnerName && std::string_view(list->_OwnerName).rfind("##Tooltip", 0) == 0 &&
                caliper_test::has_visible_indices(list)) {
                out.tooltip_replayed = true;
            }
            for (const ImDrawVert& vertex : list->VtxBuffer)
                out.colors.insert(vertex.col);
        }
    }
    out.imgui_errors = errors.count;
    return out;
}

}  // namespace

TEST_CASE("ui.disabled in the control chrome draws the chrome's disabled tokens and keeps the hover reason") {
    const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.disabled(true, function(): ()
            local _p: boolean = ui.button("Pause###b", 200, 24)
        end)
        if ui.item_hovered(true) then
            ui.tooltip("No script is attached.")
        end
    end,
}
)luau";
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    const DisabledDraw chrome = draw_disabled_button(src, true, true);
    CHECK_FALSE(chrome.error_card);
    CHECK(chrome.imgui_errors == 0);
    CHECK(chrome.stacks_restored);
    CHECK(chrome.colors.count(look.faint) > 0);        // the label
    CHECK(chrome.colors.count(look.rule_faint) > 0);   // the border
    CHECK(chrome.tooltip);                             // the reason shows on hover while disabled
    CHECK(chrome.tooltip_replayed);
    // Outside the chrome, a disabled block keeps the alpha look and the label is not the faint token.
    const DisabledDraw panel = draw_disabled_button(src, false, false);
    CHECK(panel.imgui_errors == 0);
    CHECK(panel.colors.count(look.faint) == 0);
    CHECK_FALSE(panel.tooltip);
    CHECK_FALSE(panel.tooltip_replayed);
}

TEST_CASE("ui.disabled dims a segmented control as each other control") {
    const auto draw = [](const std::string& disabled) {
        return draw_disabled_button(R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.disabled()luau" + disabled + R"luau(, function(): ()
            local _i, _c = ui.segmented("##tool", 1, { "Draw", "Erase" })
        end)
    end,
}
)luau", false, false);
    };
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    const DisabledDraw enabled = draw("false"), disabled = draw("true");
    CHECK_FALSE(enabled.error_card);
    CHECK_FALSE(disabled.error_card);
    for (const ImU32 ink : {look.text, look.ground, look.plate}) {
        CHECK(enabled.colors.count(ink) > 0);
        CHECK(disabled.colors.count(ink) == 0);
    }
}

TEST_CASE("ui.disabled in the control chrome restores the style stacks when its body raises") {
    const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.disabled(true, function(): ()
            local _p: boolean = ui.button("Pause###b", 200, 24)
            error("boom inside disabled")
        end)
    end,
}
)luau";
    const DisabledDraw out = draw_disabled_button(src, true, false);
    CHECK(out.error_card);
    CHECK(out.imgui_errors == 0);
    CHECK(out.stacks_restored);
}

TEST_CASE("ui.disabled in the control chrome draws a disabled slider without the plate fill and the accent grab") {
    const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.disabled(true, function(): ()
            local _v, _ch = ui.slider_int("##disabled_slider", 4, 0, 12, { format = "%d" })
        end)
    end,
}
)luau";
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    const DisabledDraw chrome = draw_disabled_button(src, true, false);
    CHECK_FALSE(chrome.error_card);
    CHECK(chrome.imgui_errors == 0);
    CHECK(chrome.stacks_restored);
    CHECK(chrome.colors.count(look.plate) == 0);    // no plate fill
    CHECK(chrome.colors.count(look.accent) == 0);   // no accent grab
    CHECK(chrome.colors.count(look.rule_faint) > 0);
    // Outside the chrome the slider keeps its plate and its accent grab at the alpha look.
    const DisabledDraw panel = draw_disabled_button(src, false, false);
    CHECK(panel.imgui_errors == 0);
}
