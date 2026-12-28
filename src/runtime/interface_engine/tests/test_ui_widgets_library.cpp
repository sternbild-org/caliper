// The widgets of a piece draw, and an unsafe slider format raises a script error.
#include "runtime/interface_engine/ui_widgets_library.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"
#include "../../../../tests/support/interface_engine/piece_display.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <string>
#include <string_view>

using caliper_ui::test::ImGuiErrorCounter;
using caliper_ui::test::PieceDisplay;

TEST_CASE("ui.scan_progress returns a request only for the unfinished frame") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
local done = 0
return { draw = function(_ctx: UiContext): ()
    done += 1
    ui.scan_progress(done, 2)
end }
)luau"));
    caliper_ui::test::Backend backend;
    const auto first = vm.frame({}, backend);
    REQUIRE(first.ok());
    REQUIRE(first.scan);
    REQUIRE(first.scan->units);
    CHECK(first.scan->units->done == 1);
    CHECK(first.scan->units->total == 2);

    const auto last = vm.frame({}, backend);
    REQUIRE(last.ok());
    CHECK_FALSE(last.scan);
}

TEST_CASE("ui_piece: v1 layout and controls render cleanly and reject unsafe slider formats") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;

    caliper_ui::UiPanelHost host;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    SUBCASE("all layout helpers and interactive controls render with recorded widget rects") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(ctx: UiContext): ()
        local aw, ah = ui.avail_size()
        ui.text_muted(string.format("avail=%.0fx%.0f", aw, ah))

        ui.row(function(): ()
            local _sb = ui.small_button("Step")
            local _t, _tc = ui.toggle("Live", true)
            ui.tooltip("Toggle live updates")
        end)

        ui.text("Left")
        ui.same_line(0, 8)
        ui.text_muted("Right")
        ui.separator()
        ui.spacing()
        ui.dummy(12, 4)

        ui.column(function(): ()
            ui.text("In column")
        end)
        ui.group(function(): ()
            ui.text("In group")
        end)
        ui.indent(12, function(): ()
            ui.text_muted("Indented")
        end)

        local _sl, _slc = ui.slider("LogScale", 1.0, 0.1, 100.0, { logarithmic = true, format = "%.2f" })
        local _si, _sic = ui.slider_int("Buckets", 16, 4, 64)
        local _lo, _hi, _rc = ui.range("Window", 0.2, 0.8, 0.0, 1.0, { format = "%.2f" })
        local _txt, _txc = ui.input_text("Filter", "alpha", { hint = "filter", max_length = 64 })
        local _cb, _cbc = ui.combo("Mode", 1, { "Linear", "Log", "Sqrt" })
        local _sg, _sgc = ui.segmented("Split", 2, { "Train", "Val", "Test" })
        ui.progress_bar(0.65, "65%")

        local tab_idx, _tabc = ui.tabs("QuickTabs", { "Summary", "Detail" }, 1)
        if tab_idx < 1 or tab_idx > 2 then
            error("unexpected tab index")
        end

        if ui.begin_tab_bar("ManualTabs") then
            if ui.begin_tab_item("First") then
                ui.text("Tab one")
                ui.end_tab_item()
            end
            if ui.begin_tab_item("Second") then
                ui.text("Tab two")
                ui.end_tab_item()
            end
            ui.end_tab_bar()
        end

        if ui.collapsing_header("Metrics Table", true) then
            if ui.begin_table("Metrics", 2, { borders = true, row_bg = true, resizable = true, scroll_y = true, height = 64 }) then
                ui.table_setup_column("Name", 120)
                ui.table_setup_column("Value")
                ui.table_headers_row()
                ui.table_next_row()
                if ui.table_next_column() then
                    local _sel = ui.selectable("loss", true)
                end
                if ui.table_next_column() then
                    ui.text_mono("0.125")
                end
                ui.end_table()
            end
        end

        ui.scroll("LogScroll", 260, 48, function(): ()
            ui.text_muted("Scrollable row")
        end)
    end,
}
)luau";

        host.set_piece("prog_controls", "sha256:controls", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(900.0f, 620.0f));
        ImGui::Begin("Panel Host");
        caliper_ui::UiFrameInput input;
        input.frame = 1;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(890.0f, 610.0f), input, look);
        ImGui::End();
        ImGui::Render();

        CHECK_FALSE(out.error_card);
        CHECK_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);

        const ImDrawData* dd = ImGui::GetDrawData();
        REQUIRE(dd != nullptr);
        CHECK(dd->TotalVtxCount > 0);

        int body_vtx_count = 0;
        for (int i = 0; i < dd->CmdLists.Size; ++i) {
            const ImDrawList* dl = dd->CmdLists[i];
            if (dl && dl->_OwnerName &&
                std::string_view(dl->_OwnerName).find("##ui_piece_body") != std::string_view::npos) {
                body_vtx_count += dl->VtxBuffer.Size;
            }
        }
        CHECK(body_vtx_count > 0);

        auto has_widget = [&](std::string_view kind) -> bool {
            for (const auto& w : out.widgets) {
                if (w.kind == kind && w.rect[2] > 0.0f && w.rect[3] > 0.0f)
                    return true;
            }
            return false;
        };
        CHECK(has_widget("toggle"));
        CHECK(has_widget("slider_int"));
        CHECK(has_widget("range"));
        CHECK(has_widget("input_text"));
        CHECK(has_widget("combo"));
        CHECK(has_widget("segmented"));
        CHECK(has_widget("tabs"));
    }

    SUBCASE("unsafe slider format strings fail cleanly at runtime with program.ui_error") {
        const char* kBadFormats[] = {"%s", "%n"};
        for (const char* fmt : kBadFormats) {
            const std::string src =
                "--!strict\n"
                "return {\n"
                "    draw = function(ctx: UiContext): ()\n"
                "        local _v, _c = ui.slider(\"Bad\", 0.5, 0.0, 1.0, { format = \"" +
                std::string(fmt) +
                "\" })\n"
                "    end,\n"
                "}\n";
            host.set_piece(std::string("prog_bad_fmt_") + fmt, std::string("sha256:bad_fmt_") + fmt, src);
            REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
            ImGui::Begin("Panel Host");
            caliper_ui::UiFrameInput input;
            input.frame = 1;
            const caliper_ui::UiPanelDrawOutput out =
                host.draw(ImVec2(10.0f, 30.0f), ImVec2(580.0f, 460.0f), input, look);
            ImGui::End();
            ui.end_frame();

            CHECK(out.error_card);
            CHECK(out.error.code == caliper_codes::kProgramUiError);
            CHECK_MESSAGE(errors.count == 0, errors.first_message);
        }
    }
}
