// The canvas calls of a piece keep their scope, their coordinates, their pointer and their number bounds.
#include "runtime/interface_engine/ui_canvas_library.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/headless_vector_backend.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"
#include "../../../../tests/support/interface_engine/piece_display.h"
#include "../../../../tests/support/interface_engine/recording_backend.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <cfloat>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using caliper_ui::test::HeadlessVectorBackend;
using caliper_ui::test::ImGuiErrorCounter;
using caliper_ui::test::PieceDisplay;
using caliper_ui::test::RecordingBackend;

TEST_CASE("canvas.with_space restores the scene coordinate space after a nested callback") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    if not scene.begin("trace", 200, 160) then
        error("scene did not open")
    end
    canvas.set_space("world")
    canvas.with_space("pixels", function(): ()
        if canvas.get_space() ~= "pixels" then error("wrong callback space") end
    end)
    if canvas.get_space() ~= "world" then error("wrong scene space") end
    scene.finish()
end }
)luau"));
    caliper_ui::test::Backend backend;
    CHECK(vm.frame({}, backend).ok());
}

TEST_CASE("ui_piece: canvas scope creation is refused inside plot.begin/plot.finish while drawing works") {
    struct CanvasCallCase {
        const char* name;
        const char* call_stmt;
    };

    const CanvasCallCase refused_cases[] = {
        {"begin", "local _i = canvas.begin(\"nested\", 40, 40)"},
        {"finish", "local _h = canvas.finish()"},
        {"reserve", "local _r, _i = canvas.reserve(\"nested\", 40, 40)"},
    };

    for (const CanvasCallCase& tc : refused_cases) {
        CAPTURE(tc.name);
        // Reserve a canvas before plot.begin so canvas_reserved is true, proving the
        // inside-plot scope-creation guard fires even after an earlier canvas.reserve.
        const std::string src =
            "--!strict\n"
            "return {\n"
            "    draw = function(_ctx: UiContext): ()\n"
            "        local _pre = canvas.reserve(\"pre\", 40, 20)\n"
            "        if plot.begin(\"NoCanvas\") then\n"
            "            " +
            std::string(tc.call_stmt) +
            "\n"
            "            plot.finish()\n"
            "        end\n"
            "    end,\n"
            "}\n";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        CHECK_FALSE(res.ok());
        CHECK(res.error.code == caliper_codes::kProgramUiError);
        CHECK(res.error.message.find("inside plot.begin/plot.finish") != std::string::npos);
    }

    const CanvasCallCase allowed_cases[] = {
        {"hit", "local _h = canvas.hit()"},
        {"input", "local _i = canvas.input()"},
        {"local_pointer", "local _lp = canvas.local_pointer()"},
        {"push_pop_transform", "canvas.push_transform(); canvas.pop_transform()"},
        {"reset_transform", "canvas.reset_transform()"},
        {"translate", "canvas.translate(1, 2)"},
        {"rotate", "canvas.rotate(0.5)"},
        {"scale", "canvas.scale(2.0)"},
        {"to_local", "local _x, _y = canvas.to_local(1, 2)"},
        {"to_screen", "local _x, _y = canvas.to_screen(1, 2)"},
        {"set_get_space", "canvas.set_space(\"plot\"); local _sp = canvas.get_space()"},
        {"with_space", "canvas.with_space(\"plot\", function(): () canvas.circle_filled(1, 2, 0.2, theme.accent) end)"},
        {"begin_path", "canvas.begin_path()"},
        {"move_to", "canvas.move_to(0, 0)"},
        {"line_to", "canvas.line_to(10, 10)"},
        {"quad_to", "canvas.quad_to(5, 0, 10, 10)"},
        {"cubic_to", "canvas.cubic_to(3, 0, 7, 10, 10, 10)"},
        {"arc", "canvas.arc(5, 5, 4, 0, 3.14)"},
        {"close_path", "canvas.close_path()"},
        {"fill", "canvas.begin_path(); canvas.move_to(0, 0); canvas.line_to(10, 0); canvas.line_to(5, 10); canvas.close_path(); canvas.fill(theme.accent)"},
        {"stroke", "canvas.begin_path(); canvas.move_to(0, 0); canvas.line_to(10, 10); canvas.stroke(theme.accent, 1.5)"},
        {"polygon", "canvas.polygon({ 0, 0, 10, 0, 5, 10 }, theme.accent)"},
        {"polyline", "canvas.polyline({ 0, 0, 10, 10 }, theme.accent)"},
        {"line", "canvas.line(0, 0, 10, 10, theme.accent)"},
        {"bezier_cubic", "canvas.bezier_cubic(0, 0, 3, 2, 7, 2, 10, 0, theme.accent)"},
        {"bezier_quad", "canvas.bezier_quad(0, 0, 5, 4, 10, 0, theme.accent)"},
        {"rect", "canvas.rect(0, 0, 10, 10, theme.accent)"},
        {"rect_filled", "canvas.rect_filled(0, 0, 10, 10, theme.accent)"},
        {"rounded_rect", "canvas.rounded_rect(0, 0, 10, 10, 2, theme.accent)"},
        {"rounded_rect_filled", "canvas.rounded_rect_filled(0, 0, 10, 10, 2, theme.accent)"},
        {"circle", "canvas.circle(5, 5, 4, theme.accent)"},
        {"circle_filled", "canvas.circle_filled(5, 5, 4, theme.accent)"},
        {"ellipse", "canvas.ellipse(5, 5, 4, 3, theme.accent)"},
        {"ellipse_filled", "canvas.ellipse_filled(5, 5, 4, 3, theme.accent)"},
        {"text", "canvas.text(0, 0, \"hi\", theme.text)"},
        {"text_size", "local _w, _h = canvas.text_size(\"hi\")"},
        {"image", "canvas.image(0, 0, 10, 10, { 0, 1, 1, 0 }, 2, 2)"},
    };

    for (const CanvasCallCase& tc : allowed_cases) {
        CAPTURE(tc.name);
        const std::string src =
            "--!strict\n"
            "return {\n"
            "    draw = function(_ctx: UiContext): ()\n"
            "        if plot.begin(\"PlotCanvas\") then\n"
            "            " +
            std::string(tc.call_stmt) +
            "\n"
            "            plot.finish()\n"
            "        end\n"
            "    end,\n"
            "}\n";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        CHECK_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
    }

    SUBCASE("canvas.input before canvas.reserve fails cleanly") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local _inp = canvas.input()
    end,
}
)luau";
        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
        RecordingBackend backend;
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiFrameResult res = vm.frame(input, backend);
        CHECK_FALSE(res.ok());
        CHECK(res.error.code == caliper_codes::kProgramUiError);
    }
}

TEST_CASE("ui_piece: canvas.reserve and canvas.input handle hover, drag, clicks, double-click, wheel ownership, and mods") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local r, inp = canvas.reserve("pad", 200, 120)
        local inp2 = canvas.input()
        if not table.isfrozen(inp) or not table.isfrozen(inp.buttons_down) or
           not table.isfrozen(inp.buttons_clicked) or not table.isfrozen(inp.buttons_double_clicked) or
           not table.isfrozen(inp.buttons_released) or not table.isfrozen(inp.mods) then
            error("CanvasInput tables must be readonly")
        end
        if type(inp.down) ~= "boolean" or type(inp.clicked) ~= "boolean" or
           type(inp.double_clicked) ~= "boolean" or type(inp.released) ~= "boolean" then
            error("CanvasInput primary mouse fields must be booleans")
        end
        if inp2.hovered ~= inp.hovered or inp2.active ~= inp.active or inp2.x ~= inp.x or inp2.y ~= inp.y or
           inp2.clicked ~= inp.clicked or inp2.down ~= inp.down or
           inp2.double_clicked ~= inp.double_clicked or inp2.released ~= inp.released then
            error("canvas.input() diverged from canvas.reserve second return value")
        end
        canvas.rect_filled(r.x, r.y, r.w, r.h, theme.deep)
        local b_down = 0
        if inp.down then b_down = 1 end
        local b_clicked = 0
        if inp.clicked then b_clicked = 1 end
        local b_dbl = 0
        if inp.double_clicked then b_dbl = 1 end
        local b_rel = 0
        if inp.released then b_rel = 1 end
        state.set("snap", {
            inp.hovered and 1 or 0,
            inp.active and 1 or 0,
            inp.x,
            inp.y,
            inp.dx,
            inp.dy,
            inp.drag_x,
            inp.drag_y,
            inp.wheel,
            inp.wheel_x,
            inp.buttons_down.left and 1 or 0,
            inp.buttons_down.right and 1 or 0,
            inp.buttons_down.middle and 1 or 0,
            inp.buttons_clicked.left and 1 or 0,
            inp.buttons_clicked.right and 1 or 0,
            inp.buttons_clicked.middle and 1 or 0,
            inp.buttons_double_clicked.left and 1 or 0,
            inp.buttons_double_clicked.right and 1 or 0,
            inp.buttons_double_clicked.middle and 1 or 0,
            inp.buttons_released.left and 1 or 0,
            inp.buttons_released.right and 1 or 0,
            inp.buttons_released.middle and 1 or 0,
            inp.mods.ctrl and 1 or 0,
            inp.mods.shift and 1 or 0,
            inp.mods.alt and 1 or 0,
            inp.mods.super and 1 or 0,
            b_down,
            b_clicked,
            b_dbl,
            b_rel,
        })
    end,
}
)luau";

    caliper_ui::UiPanelHost host;
    host.set_piece("prog_canvas_inp", "sha256:canvas_inp", src);
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

    std::uint64_t frame_num = 0;
    auto run_frame = [&]() -> caliper_ui::UiPanelDrawOutput {
        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
        ImGui::Begin("Canvas Host");
        caliper_ui::UiFrameInput input;
        input.frame = ++frame_num;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(20.0f, 40.0f), ImVec2(600.0f, 440.0f), input, look);
        ImGui::End();
        ui.end_frame();
        REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
        REQUIRE_FALSE(out.state_writes.empty());
        return out;
    };

    auto snap_at = [](const caliper_ui::UiPanelDrawOutput& out, std::size_t idx) -> double {
        REQUIRE(out.state_writes.size() == 1);
        REQUIRE(out.state_writes[0].value.is_array());
        REQUIRE(idx < out.state_writes[0].value.size());
        return out.state_writes[0].value[idx].get<double>();
    };

    ImGuiIO& io = ImGui::GetIO();

    // Frame 1: cursor outside canvas to obtain canvas rect.
    io.AddMousePosEvent(5.0f, 5.0f);
    const auto f1 = run_frame();
    REQUIRE(f1.widgets.size() == 1);
    REQUIRE(f1.widgets[0].kind == "canvas");
    const float rx = f1.widgets[0].rect[0];
    const float ry = f1.widgets[0].rect[1];
    const float rw = f1.widgets[0].rect[2];
    const float rh = f1.widgets[0].rect[3];
    CHECK(snap_at(f1, 0) == 0.0);   // hovered
    CHECK(snap_at(f1, 1) == 0.0);   // active
    CHECK(snap_at(f1, 26) == 0.0);  // down (idle -> false)
    CHECK(snap_at(f1, 27) == 0.0);  // clicked (idle -> false)
    CHECK(snap_at(f1, 28) == 0.0);  // double_clicked (idle -> false)
    CHECK(snap_at(f1, 29) == 0.0);  // released (idle -> false)

    // Frame 2: hover at local (50, 40).
    const float cx = rx + 50.0f;
    const float cy = ry + 40.0f;
    io.AddMousePosEvent(cx, cy);
    const auto f2 = run_frame();
    CHECK(snap_at(f2, 0) == 1.0);   // hovered
    CHECK(snap_at(f2, 1) == 0.0);   // active
    CHECK(snap_at(f2, 2) == doctest::Approx(50.0));
    CHECK(snap_at(f2, 3) == doctest::Approx(40.0));
    CHECK(snap_at(f2, 26) == 0.0);  // down (idle -> false)
    CHECK(snap_at(f2, 27) == 0.0);  // clicked (idle -> false)
    CHECK(snap_at(f2, 28) == 0.0);  // double_clicked (idle -> false)
    CHECK(snap_at(f2, 29) == 0.0);  // released (idle -> false)

    // Frame 2b: verify all 4 modifier keys report accurately while hovering (separate from
    // Left press because macOS ConfigMacOSXBehaviors swaps Ctrl/Super and aliases Super+Left -> Right).
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(ImGuiMod_Shift, true);
    io.AddKeyEvent(ImGuiMod_Alt, true);
    io.AddKeyEvent(ImGuiMod_Super, true);
    const auto f2_mods = run_frame();
    CHECK(snap_at(f2_mods, 0) == 1.0);   // hovered
    CHECK(snap_at(f2_mods, 22) == 1.0);  // ctrl
    CHECK(snap_at(f2_mods, 23) == 1.0);  // shift
    CHECK(snap_at(f2_mods, 24) == 1.0);  // alt
    CHECK(snap_at(f2_mods, 25) == 1.0);  // super

    // Release Ctrl and Super before testing Left-button drag across all platforms.
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    io.AddKeyEvent(ImGuiMod_Super, false);
    run_frame();

    // Frame 3: press left button with Shift/Alt held.
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    const auto f3 = run_frame();
    CHECK(snap_at(f3, 0) == 1.0);   // hovered
    CHECK(snap_at(f3, 1) == 1.0);   // active
    CHECK(snap_at(f3, 10) == 1.0);  // buttons_down.left
    CHECK(snap_at(f3, 26) == 1.0);  // down
    CHECK(snap_at(f3, 27) == 0.0);  // clicked
    CHECK(snap_at(f3, 22) == 0.0);  // ctrl
    CHECK(snap_at(f3, 23) == 1.0);  // shift
    CHECK(snap_at(f3, 24) == 1.0);  // alt
    CHECK(snap_at(f3, 25) == 0.0);  // super

    // Frame 4: drag +20, +15 while still inside canvas.
    io.AddMousePosEvent(cx + 20.0f, cy + 15.0f);
    const auto f4 = run_frame();
    CHECK(snap_at(f4, 0) == 1.0);   // hovered
    CHECK(snap_at(f4, 1) == 1.0);   // active
    CHECK(snap_at(f4, 4) == doctest::Approx(20.0));  // dx
    CHECK(snap_at(f4, 5) == doctest::Approx(15.0));  // dy
    CHECK(snap_at(f4, 6) == doctest::Approx(20.0));  // drag_x
    CHECK(snap_at(f4, 7) == doctest::Approx(15.0));  // drag_y

    // Frame 5: drag outside canvas bounds -> hovered=false, active=true, down=true.
    const float out_x = rx + rw + 60.0f;
    const float out_y = ry + rh + 50.0f;
    io.AddMousePosEvent(out_x, out_y);
    const auto f5 = run_frame();
    CHECK(snap_at(f5, 0) == 0.0);   // hovered
    CHECK(snap_at(f5, 1) == 1.0);   // active
    CHECK(snap_at(f5, 10) == 1.0);  // buttons_down.left
    CHECK(snap_at(f5, 26) == 1.0);  // down
    CHECK(snap_at(f5, 6) == doctest::Approx(out_x - cx));
    CHECK(snap_at(f5, 7) == doctest::Approx(out_y - cy));

    // Frame 6: release outside canvas -> active=false, released=true, clicked=false.
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    io.AddKeyEvent(ImGuiMod_Shift, false);
    io.AddKeyEvent(ImGuiMod_Alt, false);
    io.AddKeyEvent(ImGuiMod_Super, false);
    const auto f6 = run_frame();
    CHECK(snap_at(f6, 0) == 0.0);   // hovered
    CHECK(snap_at(f6, 1) == 0.0);   // active
    CHECK(snap_at(f6, 13) == 0.0);  // buttons_clicked.left == false
    CHECK(snap_at(f6, 19) == 1.0);  // buttons_released.left == true
    CHECK(snap_at(f6, 26) == 0.0);  // down == false
    CHECK(snap_at(f6, 27) == 0.0);  // clicked == false
    CHECK(snap_at(f6, 29) == 1.0);  // released == true

    // Clean left, right, and middle clicks inside canvas (at a distinct point > MouseDoubleClickMaxDist
    // from the prior drag start so the first left press starts a fresh click sequence).
    io.AddMousePosEvent(cx + 30.0f, cy + 20.0f);
    run_frame();  // settle hover

    // Left click (and follow immediately with a 2nd press for double-click).
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    const auto fl_down = run_frame();
    CHECK(snap_at(fl_down, 1) == 1.0);
    CHECK(snap_at(fl_down, 10) == 1.0);  // buttons_down.left
    CHECK(snap_at(fl_down, 26) == 1.0);  // down
    CHECK(snap_at(fl_down, 27) == 0.0);  // clicked

    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    const auto fl_up = run_frame();
    CHECK(snap_at(fl_up, 13) == 1.0);  // buttons_clicked.left
    CHECK(snap_at(fl_up, 19) == 1.0);  // buttons_released.left
    CHECK(snap_at(fl_up, 27) == 1.0);  // clicked
    CHECK(snap_at(fl_up, 29) == 1.0);  // released

    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    const auto fl_dbl = run_frame();
    CHECK(snap_at(fl_dbl, 16) == 1.0);  // buttons_double_clicked.left
    CHECK(snap_at(fl_dbl, 28) == 1.0);  // double_clicked
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    run_frame();

    // Right click: buttons_*.right fires, primary (left) booleans stay false.
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
    const auto fr_down = run_frame();
    CHECK(snap_at(fr_down, 11) == 1.0);  // buttons_down.right
    CHECK(snap_at(fr_down, 26) == 0.0);  // down (left) stays false
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
    const auto fr_up = run_frame();
    CHECK(snap_at(fr_up, 14) == 1.0);  // buttons_clicked.right
    CHECK(snap_at(fr_up, 20) == 1.0);  // buttons_released.right
    CHECK(snap_at(fr_up, 27) == 0.0);  // clicked (left) stays false
    CHECK(snap_at(fr_up, 29) == 0.0);  // released (left) stays false

    // Middle click: buttons_*.middle fires, primary (left) booleans stay false.
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
    const auto fm_down = run_frame();
    CHECK(snap_at(fm_down, 12) == 1.0);  // buttons_down.middle
    CHECK(snap_at(fm_down, 26) == 0.0);  // down (left) stays false
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
    const auto fm_up = run_frame();
    CHECK(snap_at(fm_up, 15) == 1.0);  // buttons_clicked.middle
    CHECK(snap_at(fm_up, 21) == 1.0);  // buttons_released.middle
    CHECK(snap_at(fm_up, 27) == 0.0);  // clicked (left) stays false
    CHECK(snap_at(fm_up, 29) == 0.0);  // released (left) stays false

    CHECK_MESSAGE(errors.count == 0, errors.first_message);

    SUBCASE("canvas claims mouse wheel ownership inside ui.scroll so scroll Y stays 0") {
        const std::string scroll_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        ui.scroll("WheelScroll", 300, 120, function(): ()
            local r, inp = canvas.reserve("wheel_canvas", 240, 90)
            canvas.rect_filled(r.x, r.y, r.w, r.h, theme.deep)
            ui.dummy(240, 400)
            state.set("w", { r.y, inp.hovered and 1 or 0, inp.wheel, inp.wheel_x })
        end)
    end,
}
)luau";
        caliper_ui::UiPanelHost shost;
        shost.set_piece("prog_wheel_scroll", "sha256:wheel_scroll", scroll_src);
        REQUIRE_MESSAGE(shost.diagnostic().ok(), shost.diagnostic().code << ": " << shost.diagnostic().message);

        auto run_scroll_frame = [&]() -> caliper_ui::UiPanelDrawOutput {
            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
            ImGui::Begin("Scroll Wheel Host");
            caliper_ui::UiFrameInput input;
            input.frame = ++frame_num;
            const caliper_ui::UiPanelDrawOutput out =
                shost.draw(ImVec2(20.0f, 40.0f), ImVec2(600.0f, 440.0f), input, look);
            ImGui::End();
            ui.end_frame();
            REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
            return out;
        };

        // Frame 1: discover canvas rect.
        io.AddMousePosEvent(5.0f, 5.0f);
        const auto sf1 = run_scroll_frame();
        REQUIRE(sf1.widgets.size() == 1);
        const float scx = sf1.widgets[0].rect[0] + 40.0f;
        const float scy = sf1.widgets[0].rect[1] + 40.0f;
        const double initial_ry = sf1.state_writes[0].value[0].get<double>();

        // Frame 2: hover canvas so SetItemKeyOwner claims wheel for next frame.
        io.AddMousePosEvent(scx, scy);
        const auto sf2 = run_scroll_frame();
        CHECK(sf2.state_writes[0].value[1].get<double>() == 1.0);

        // Frame 3: send wheel event while hovered -> canvas gets wheel and scroll stays at y=0.
        io.AddMouseWheelEvent(0.5f, -2.0f);
        const auto sf3 = run_scroll_frame();
        CHECK(sf3.state_writes[0].value[1].get<double>() == 1.0);
        CHECK(sf3.state_writes[0].value[2].get<double>() == doctest::Approx(-2.0));
        CHECK(sf3.state_writes[0].value[3].get<double>() == doctest::Approx(0.5));
        CHECK(sf3.state_writes[0].value[0].get<double>() == doctest::Approx(initial_ry));

        // Frame 4: verify child window scroll Y remained 0 after the wheel frame.
        const auto sf4 = run_scroll_frame();
        CHECK(sf4.state_writes[0].value[0].get<double>() == doctest::Approx(initial_ry));
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }
}

TEST_CASE("ui_piece: headless VectorSurface hit-testing, evenodd holes, transforms, and error isolation") {
    SUBCASE("painter-order hit-testing, evenodd hole exclusion, transforms, and failed-frame cache isolation") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local mode_raw = state.get("mode")
        local mode: number = if type(mode_raw) == "number" then mode_raw else 0

        local inp = canvas.begin("vec", 300, 200)
        state.set("cached_hit", inp.hit or "none")

        -- Background filled rect
        canvas.rect_filled(10, 10, 180, 140, theme.plate, { id = "bg" })
        local h_after_bg = canvas.hit()
        state.set("after_bg", h_after_bg or "none")

        -- Holed path with evenodd vs nonzero: outer [30..130, 30..130], inner hole [60..100, 60..100]
        canvas.begin_path()
        canvas.move_to(30, 30)
        canvas.line_to(130, 30)
        canvas.line_to(130, 130)
        canvas.line_to(30, 130)
        canvas.close_path()
        canvas.move_to(60, 60)
        canvas.line_to(100, 60)
        canvas.line_to(100, 100)
        canvas.line_to(60, 100)
        canvas.close_path()
        local rule = if mode == 1 then "nonzero" else "evenodd"
        canvas.fill(theme.accent, { rule = rule, id = "donut" })

        -- Overlapping front shape inside nested transform: translate(150, 80) + scale(2) -> local (0, 0) = canvas (150, 80), r=10 -> r=20
        canvas.push_transform()
        canvas.translate(150, 80)
        canvas.scale(2.0)
        local lp = canvas.local_pointer()
        state.set("lp_xy", { lp.x, lp.y, lp.origin_x, lp.origin_y, lp.drag_x, lp.drag_y })
        local sx, sy = canvas.to_screen(5, -3)
        local lx, ly = canvas.to_local(sx, sy)
        state.set("roundtrip", { sx, sy, lx, ly })
        canvas.circle_filled(0, 0, 10, theme.warning, { id = "front" })
        canvas.pop_transform()

        -- Curves and stroke joins/caps
        canvas.bezier_cubic(10, 160, 60, 130, 120, 190, 180, 160, theme.line, 4.0, { cap = "round", join = "round", id = "cubic" })
        canvas.bezier_quad(190, 160, 230, 120, 280, 160, theme.status_run, 3.0, { cap = "square", join = "bevel", id = "quad" })
        canvas.rounded_rect_filled(200, 20, 70, 40, 8, theme.deep, { id = "rrect" })
        canvas.rounded_rect(200, 20, 70, 40, 8, theme.rule, 1.5, { join = "miter", miter_limit = 4.0 })
        canvas.ellipse_filled(240, 100, 30, 18, theme.plate_hover, { id = "oval" })
        canvas.ellipse(240, 100, 30, 18, theme.line, 1.0)
        canvas.text(240, 100, "OVAL", theme.text, { mono = true, size = 14, align_x = 0.5, align_y = 0.5, id = "oval_txt" })

        local final_hit = canvas.finish()
        state.set("final_hit", final_hit or "none")

        if mode == 99 then
            error("simulated post-finish fault")
        end
    end,
}
)luau";

        caliper_ui::UiVm vm;
        REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);

        HeadlessVectorBackend backend;
        backend.canvas_origin = ImVec2(100.0f, 50.0f);

        auto find_state = [](const caliper_ui::UiFrameResult& r, const char* id) -> nlohmann::json {
            for (const auto& w : r.state_writes) {
                if (w.id == id)
                    return w.value;
            }
            return nullptr;
        };

        // Frame 1: Pointer at canvas (80, 80) = inside inner hole of "donut" -> evenodd misses "donut", hits "bg"!
        backend.next_input = caliper_ui::UiCanvasInput{};
        backend.next_input.hovered = true;
        backend.next_input.x = 80.0f;
        backend.next_input.y = 80.0f;
        backend.next_input.origin_x = 70.0f;
        backend.next_input.origin_y = 60.0f;

        caliper_ui::UiFrameInput in1;
        in1.frame = 1;
        const auto r1 = vm.frame(in1, backend);
        REQUIRE_MESSAGE(r1.ok(), r1.error.code << ": " << r1.error.message);
        CHECK(backend.last_triangles > 0);
        CHECK(find_state(r1, "cached_hit") == "none");
        CHECK(find_state(r1, "after_bg") == "bg");
        CHECK(find_state(r1, "final_hit") == "bg");
        CHECK(vm.last_canvas_hit("vec") == "bg");

        // Verify local_pointer under translate(150, 80) + scale(2.0):
        // canvas (80, 80) -> local ((80 - 150)/2, (80 - 80)/2) = (-35, 0)
        // origin (70, 60) -> local ((70 - 150)/2, (60 - 80)/2) = (-40, -10) -> drag = (+5, +10)
        const auto lp1 = find_state(r1, "lp_xy");
        REQUIRE(lp1.is_array());
        CHECK(lp1[0].get<double>() == doctest::Approx(-35.0));
        CHECK(lp1[1].get<double>() == doctest::Approx(0.0));
        CHECK(lp1[2].get<double>() == doctest::Approx(-40.0));
        CHECK(lp1[3].get<double>() == doctest::Approx(-10.0));
        CHECK(lp1[4].get<double>() == doctest::Approx(5.0));
        CHECK(lp1[5].get<double>() == doctest::Approx(10.0));

        // Verify to_screen / to_local roundtrip: local (5, -3) -> screen (100+150+10, 50+80-6) = (260, 124)
        const auto rt1 = find_state(r1, "roundtrip");
        REQUIRE(rt1.is_array());
        CHECK(rt1[0].get<double>() == doctest::Approx(260.0));
        CHECK(rt1[1].get<double>() == doctest::Approx(124.0));
        CHECK(rt1[2].get<double>() == doctest::Approx(5.0));
        CHECK(rt1[3].get<double>() == doctest::Approx(-3.0));

        // Frame 2: Same point (80, 80) with mode=1 ("nonzero") -> both CW loops give winding 2 != 0 -> hits "donut"!
        // Also sees Frame 1's cached_hit == "bg".
        caliper_ui::UiFrameInput in2;
        in2.frame = 2;
        in2.states["mode"] = 1;
        const auto r2 = vm.frame(in2, backend);
        REQUIRE_MESSAGE(r2.ok(), r2.error.code << ": " << r2.error.message);
        CHECK(find_state(r2, "cached_hit") == "bg");
        CHECK(find_state(r2, "final_hit") == "donut");
        CHECK(vm.last_canvas_hit("vec") == "donut");

        // Frame 3: Pointer at (155, 80) where "bg" and transformed "front" overlap -> painter's order hits "front"!
        backend.next_input.x = 155.0f;
        backend.next_input.y = 80.0f;
        caliper_ui::UiFrameInput in3;
        in3.frame = 3;
        const auto r3 = vm.frame(in3, backend);
        REQUIRE_MESSAGE(r3.ok(), r3.error.code << ": " << r3.error.message);
        CHECK(find_state(r3, "cached_hit") == "donut");
        CHECK(find_state(r3, "after_bg") == "bg");
        CHECK(find_state(r3, "final_hit") == "front");
        CHECK(vm.last_canvas_hit("vec") == "front");

        // Frame 4: Move to "rrect" at (220, 35) and throw after canvas.finish() -> failed frame MUST NOT corrupt last_canvas_hit!
        backend.next_input.x = 220.0f;
        backend.next_input.y = 35.0f;
        caliper_ui::UiFrameInput in4;
        in4.frame = 4;
        in4.states["mode"] = 99;
        const auto r4 = vm.frame(in4, backend);
        CHECK_FALSE(r4.ok());
        CHECK(r4.error.code == caliper_codes::kProgramUiError);
        CHECK(vm.last_canvas_hit("vec") == "front");
    }

    SUBCASE("invalid option strings, transform underflow, and unstarted canvas errors") {
        struct ErrorCase {
            const char* name;
            const char* body;
            const char* expected_substr;
        };

        const ErrorCase cases[] = {
            {"bad_fill_rule",
             "canvas.begin(\"c\", 100, 100); canvas.rect_filled(0, 0, 10, 10, theme.accent, { rule = \"winding\" })",
             "FillOpts.rule"},
            {"unknown_fill_key",
             "canvas.begin(\"c\", 100, 100); canvas.rect_filled(0, 0, 10, 10, theme.accent, { fill_rule = \"evenodd\" })",
             "unknown canvas FillOpts key"},
            {"bad_stroke_join",
             "canvas.begin(\"c\", 100, 100); canvas.line(0, 0, 10, 10, theme.accent, 2.0, { join = \"sharp\" })",
             "StrokeOpts.join"},
            {"unknown_stroke_key",
             "canvas.begin(\"c\", 100, 100); canvas.line(0, 0, 10, 10, theme.accent, 2.0, { line_cap = \"round\" })",
             "unknown canvas StrokeOpts key"},
            {"bad_stroke_cap",
             "canvas.begin(\"c\", 100, 100); canvas.line(0, 0, 10, 10, theme.accent, 2.0, { cap = \"flat\" })",
             "StrokeOpts.cap"},
            {"unknown_text_key",
             "canvas.begin(\"c\", 100, 100); canvas.text(0, 0, \"hi\", theme.text, { weight = 700 })",
             "unknown canvas CanvasTextOpts key"},
            {"negative_hit_padding",
             "canvas.begin(\"c\", 100, 100); canvas.rect_filled(0, 0, 10, 10, theme.accent, { hit_padding = -2 })",
             "hit_padding"},
            {"negative_arc_radius",
             "canvas.begin(\"c\", 100, 100); canvas.arc(10, 10, -5, 0, 3.14)",
             "non-negative"},
            {"pop_transform_underflow",
             "canvas.begin(\"c\", 100, 100); canvas.pop_transform()",
             "underflow"},
            {"before_begin_hit",
             "local _h = canvas.hit()",
             "canvas.begin or canvas.reserve"},
            {"before_begin_local_pointer",
             "local _lp = canvas.local_pointer()",
             "canvas.begin or canvas.reserve"},
            {"after_finish_draw",
             "canvas.begin(\"c\", 100, 100); canvas.finish(); canvas.rect_filled(0, 0, 10, 10, theme.accent)",
             "canvas.begin or canvas.reserve"},
        };

        for (const ErrorCase& tc : cases) {
            CAPTURE(tc.name);
            const std::string src =
                "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        " +
                std::string(tc.body) + "\n    end,\n}\n";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            HeadlessVectorBackend backend;
            caliper_ui::UiFrameInput in;
            const auto res = vm.frame(in, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiError);
            CHECK_MESSAGE(
                res.error.message.find(tc.expected_substr) != std::string::npos,
                "actual message: " << res.error.message);
        }
    }
}

TEST_CASE("ui_piece: the canvas enforces scope and numeric bounds") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    SUBCASE("F2: canvas.begin rejects non-tooltip ui.* and plot.begin, allows ui.tooltip, and canvas.reserve syncs closure") {
        auto run_both_backends = [&](const std::string& src, bool expect_ok, const char* expected_substr) {
            // HeadlessVectorBackend
            {
                caliper_ui::UiVm vm;
                REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
                HeadlessVectorBackend backend;
                caliper_ui::UiFrameInput in;
                const auto res = vm.frame(in, backend);
                if (expect_ok) {
                    CHECK_MESSAGE(res.ok(), res.error.code << ": " << res.error.message);
                } else {
                    CHECK_FALSE(res.ok());
                    CHECK(res.error.code == caliper_codes::kProgramUiError);
                    CHECK_MESSAGE(
                        res.error.message.find(expected_substr) != std::string::npos,
                        "headless actual: " << res.error.message);
                }
            }
            // ImGuiUiBackend via UiPanelHost
            {
                caliper_ui::UiPanelHost host;
                host.set_piece("prog_f2", "sha256:f2", src);
                REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

                ui.new_frame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(480.0f, 360.0f));
                ImGui::Begin("F2 Host");
                caliper_ui::UiFrameInput in;
                const auto out = host.draw(ImVec2(10.0f, 30.0f), ImVec2(460.0f, 340.0f), in, look);
                ImGui::End();
                ui.end_frame();

                if (expect_ok) {
                    CHECK_FALSE(out.error_card);
                    CHECK_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
                } else {
                    CHECK(out.error_card);
                    CHECK(out.error.code == caliper_codes::kProgramUiError);
                    CHECK_MESSAGE(
                        out.error.message.find(expected_substr) != std::string::npos,
                        "imgui actual: " << out.error.message);
                }
            }
        };

        // canvas.begin -> ui.text refused
        run_both_backends(
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    canvas.begin(\"c\", 120, 80)\n"
            "    ui.text(\"interleaved\")\n"
            "    canvas.finish()\nend }\n",
            /*expect_ok=*/false,
            "call canvas.finish() before calling ui.* or plot.*");

        // canvas.begin -> plot.begin refused
        run_both_backends(
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    canvas.begin(\"c\", 120, 80)\n"
            "    if plot.begin(\"p\") then plot.finish() end\n"
            "    canvas.finish()\nend }\n",
            /*expect_ok=*/false,
            "call canvas.finish() before calling ui.* or plot.*");

        // canvas.begin -> ui.tooltip -> canvas.rect_filled -> canvas.finish succeeds
        run_both_backends(
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    canvas.begin(\"c\", 120, 80)\n"
            "    ui.tooltip(\"inside canvas\")\n"
            "    canvas.rect_filled(0, 0, 50, 50, theme.accent)\n"
            "    canvas.finish()\nend }\n",
            /*expect_ok=*/true,
            "");

        // canvas.reserve -> canvas.rect_filled -> ui.text -> canvas.rect_filled refused on both backends
        run_both_backends(
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    local r = canvas.reserve(\"c\", 120, 80)\n"
            "    canvas.rect_filled(r.x, r.y, 40, 40, theme.accent)\n"
            "    ui.text(\"closes legacy canvas\")\n"
            "    canvas.rect_filled(r.x, r.y, 20, 20, theme.line)\nend }\n",
            /*expect_ok=*/false,
            "canvas.begin or canvas.reserve must be called before drawing");

        // canvas.begin left open across ui.scroll exit refused on both backends
        run_both_backends(
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    ui.scroll(\"s\", 200, 100, function(): ()\n"
            "        canvas.begin(\"c\", 120, 80)\n"
            "        canvas.rect_filled(0, 0, 40, 40, theme.accent)\n"
            "    end)\nend }\n",
            /*expect_ok=*/false,
            "call canvas.finish() before calling ui.* or plot.*");

        // canvas.reserve inside ui.scroll closes on scroll exit, so later draw fails cleanly on both backends
        run_both_backends(
            "--!strict\nreturn { draw = function(_ctx: UiContext): ()\n"
            "    ui.scroll(\"s\", 200, 100, function(): ()\n"
            "        local r = canvas.reserve(\"c\", 120, 80)\n"
            "        canvas.rect_filled(r.x, r.y, 40, 40, theme.accent)\n"
            "    end)\n"
            "    canvas.rect_filled(0, 0, 20, 20, theme.line)\nend }\n",
            /*expect_ok=*/false,
            "canvas.begin or canvas.reserve must be called before drawing");

        // Direct ImGuiUiBackend check: closed vector surface returns false with error instead of silently dropping
        {
            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f));
            ImGui::Begin("F2 Direct Backend");
            std::vector<caliper_ui::UiWidgetRect> widgets;
            caliper_ui::ImGuiUiBackend backend(look, ImVec2(10.0f, 30.0f), ImVec2(380.0f, 280.0f), widgets);
            (void)backend.canvas_begin("direct", 120.0f, 80.0f);
            backend.finish_open_canvas_for_imgui();
            std::string err;
            const bool ok = backend.canvas_rect_filled_ex(
                0.0f, 0.0f, 20.0f, 20.0f, 0xffffffffu, caliper_ui::UiCanvasFillOptions{}, true, &err);
            CHECK_FALSE(ok);
            CHECK_FALSE(err.empty());
            ImGui::End();
            ui.end_frame();
        }
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("F3 & F7: float overflow, NaN/Inf, oversized dimensions, odd flat arrays, and record point tables fail cleanly") {
        struct BadCase {
            const char* name;
            const char* body;
        };
        const BadCase cases[] = {
            {"begin_1e300", "canvas.begin(\"c\", 1e300, 100)"},
            {"begin_neg1e300", "canvas.begin(\"c\", -1e300, 100)"},
            {"begin_nan", "canvas.begin(\"c\", 0/0, 100)"},
            {"begin_inf", "canvas.begin(\"c\", 1/0, 100)"},
            {"begin_oversized_w", "canvas.begin(\"c\", 1e6, 100)"},
            {"begin_zero_w", "canvas.begin(\"c\", 0, 100)"},
            {"reserve_oversized_h", "local _r = canvas.reserve(\"c\", 100, 20000)"},
            {"reserve_1e300", "local _r = canvas.reserve(\"c\", 100, 1e300)"},
            {"translate_1e300", "canvas.begin(\"c\", 100, 100); canvas.translate(1e300, 0)"},
            {"translate_neg1e300", "canvas.begin(\"c\", 100, 100); canvas.translate(0, -1e300)"},
            {"translate_nan", "canvas.begin(\"c\", 100, 100); canvas.translate(0/0, 0)"},
            {"translate_inf", "canvas.begin(\"c\", 100, 100); canvas.translate(1/0, 0)"},
            {"rect_filled_1e300", "canvas.begin(\"c\", 100, 100); canvas.rect_filled(1e300, 0, 10, 10, theme.accent)"},
            {"fill_opts_hit_padding_1e300", "canvas.begin(\"c\", 100, 100); canvas.rect_filled(0, 0, 10, 10, theme.accent, { hit_padding = 1e300 })"},
            {"stroke_opts_miter_1e300", "canvas.begin(\"c\", 100, 100); canvas.line(0, 0, 10, 10, theme.accent, 2, { miter_limit = 1e300 })"},
            {"stroke_opts_pad_1e300", "canvas.begin(\"c\", 100, 100); canvas.line(0, 0, 10, 10, theme.accent, 2, { hit_padding = 1e300 })"},
            {"text_opts_size_1e300", "canvas.begin(\"c\", 100, 100); canvas.text(0, 0, \"hi\", theme.text, { size = 1e300 })"},
            {"text_opts_align_1e300", "canvas.begin(\"c\", 100, 100); canvas.text(0, 0, \"hi\", theme.text, { align_x = 1e300 })"},
            {"points_pair_1e300", "canvas.begin(\"c\", 100, 100); canvas.polygon({ { 0, 0 }, { 1e300, 10 }, { 10, 20 } }, theme.accent)"},
            {"points_flat_1e300", "canvas.begin(\"c\", 100, 100); canvas.polygon({ 0, 0, 1e300, 10, 10, 20 }, theme.accent)"},
            {"points_flat_odd", "canvas.begin(\"c\", 100, 100); canvas.polygon({ 10, 20, 30 }, theme.accent)"},
            {"points_flat_odd_nan", "canvas.begin(\"c\", 100, 100); canvas.polyline({ 10, 20, 0/0 }, theme.accent)"},
            {"points_record_table", "canvas.begin(\"c\", 100, 100); local bad: any = { x = 10, y = 20 }; canvas.polygon(bad, theme.accent)"},
        };

        for (const BadCase& tc : cases) {
            CAPTURE(tc.name);
            const std::string src =
                "--!strict\nreturn {\n    draw = function(_ctx: UiContext): ()\n        " +
                std::string(tc.body) + "\n    end,\n}\n";
            caliper_ui::UiVm vm;
            REQUIRE_MESSAGE(vm.load(src), vm.diagnostic().code << ": " << vm.diagnostic().message);
            HeadlessVectorBackend backend;
            caliper_ui::UiFrameInput in;
            const auto res = vm.frame(in, backend);
            CHECK_FALSE(res.ok());
            CHECK(res.error.code == caliper_codes::kProgramUiError);
        }
    }

    SUBCASE("F6: outside-canvas release frame preserves inp.dx/dy and local_pointer dx/dy") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local inp = canvas.begin("outside_rel", 120, 80)
        canvas.push_transform()
        canvas.scale(2.0, 2.0)
        local lp = canvas.local_pointer()
        canvas.rect_filled(0, 0, 60, 40, theme.deep)
        canvas.pop_transform()
        canvas.finish()
        state.set("delta", {
            inp.hovered and 1 or 0,
            inp.active and 1 or 0,
            inp.released and 1 or 0,
            inp.dx,
            inp.dy,
            lp.dx,
            lp.dy,
        })
    end,
}
)luau";
        caliper_ui::UiPanelHost host;
        host.set_piece("prog_out_rel", "sha256:out_rel", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

        std::uint64_t frame_num = 0;
        auto run_frame = [&]() {
            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
            ImGui::Begin("Outside Release Host");
            caliper_ui::UiFrameInput input;
            input.frame = ++frame_num;
            const auto out = host.draw(ImVec2(20.0f, 30.0f), ImVec2(600.0f, 440.0f), input, look);
            ImGui::End();
            ui.end_frame();
            REQUIRE_MESSAGE(out.error.ok(), out.error.message);
            return out;
        };
        auto get_state = [](const caliper_ui::UiPanelDrawOutput& out, const char* id) -> nlohmann::json {
            for (const auto& w : out.state_writes) {
                if (w.id == id)
                    return w.value;
            }
            return nullptr;
        };

        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        const auto f1 = run_frame();
        REQUIRE(f1.widgets.size() == 1);
        const float rx = f1.widgets[0].rect[0];
        const float ry = f1.widgets[0].rect[1];

        // Hover and press inside canvas
        io.AddMousePosEvent(rx + 40.0f, ry + 30.0f);
        (void)run_frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        (void)run_frame();

        // Drag outside canvas bounds (canvas is 120x80)
        io.AddMousePosEvent(rx + 200.0f, ry + 150.0f);
        (void)run_frame();

        // Move +16, +8 and release on the same frame while outside canvas
        io.AddMousePosEvent(rx + 216.0f, ry + 158.0f);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        const auto f_rel = run_frame();
        const auto d = get_state(f_rel, "delta");
        REQUIRE(d.is_array());
        CHECK(d[0].get<double>() == 0.0);  // hovered == false
        CHECK(d[1].get<double>() == 0.0);  // active == false
        CHECK(d[2].get<double>() == 1.0);  // released == true
        CHECK(d[3].get<double>() == doctest::Approx(16.0));
        CHECK(d[4].get<double>() == doctest::Approx(8.0));
        CHECK(d[5].get<double>() == doctest::Approx(8.0));  // scaled by 1/2
        CHECK(d[6].get<double>() == doctest::Approx(4.0));  // scaled by 1/2
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }
}
