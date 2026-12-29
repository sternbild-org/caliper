// A canvas of the panel clips its draw list, keeps its coordinates and belongs to one thread.
#include "runtime/interface_engine/ui_imgui_canvas.h"

#include "protocol/caliper_codes.gen.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/imgui_error_counter.h"
#include "../../../../tests/support/interface_engine/piece_display.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <cfloat>
#include <cstdint>
#include <future>
#include <string>
#include <vector>

using caliper_ui::test::ImGuiErrorCounter;
using caliper_ui::test::PieceDisplay;

TEST_CASE("a canvas keeps its full bounds and numbers images across open calls") {
    auto* previous = ImGui::GetCurrentContext();
    auto* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(640, 480);
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImVec2(360, 240));
    ImGui::Begin("canvas");
    caliper_ui::ImGuiCanvas canvas;
    CHECK(canvas.draw_list() == nullptr);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImRect panel(pos.x + 5, pos.y, pos.x + 40, pos.y + 30);
    const ImRect item = canvas.open("first", 80, 60, panel);
    CHECK(item.GetWidth() == 80);
    CHECK(canvas.bounds().GetHeight() == 60);
    CHECK(canvas.clip().Min.x == panel.Min.x);
    CHECK(canvas.clip().Max.y == panel.Max.y);
    CHECK(canvas.draw_list() == ImGui::GetWindowDrawList());
    CHECK(canvas.next_image() == 0);
    canvas.close();
    CHECK(canvas.draw_list() == nullptr);
    canvas.open("below panel", 80, 60, panel);
    CHECK(canvas.draw_list() == nullptr);
    CHECK(canvas.next_image() == 1);
    canvas.close();
    ImGui::End();
    ImGui::EndFrame();
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}

TEST_CASE("ui_piece: a canvas that another thread owns gives the piece an error and leaves the window whole") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    caliper_ui::UiVm vm;
    REQUIRE_MESSAGE(vm.load(R"luau(
return {
    draw = function(ctx)
        canvas.begin("vec", 100, 60)
        canvas.finish()
    end,
}
)luau"), vm.diagnostic().code << ": " << vm.diagnostic().message);

    ui.new_frame();
    ImGui::Begin("owned_elsewhere");
    {
        std::vector<caliper_ui::UiWidgetRect> widgets;
        caliper_ui::ImGuiUiBackend backend(look, ImVec2(10.0f, 30.0f), ImVec2(380.0f, 280.0f), widgets);
        std::async(std::launch::async, [&] { (void)backend.canvas_hit(); }).get();
        const auto refused = vm.frame({}, backend);
        CHECK(refused.error.code == caliper_codes::kProgramUiError);
        CHECK(refused.error.message.find(caliper_codes::kThreadNotOwner) != std::string::npos);
        backend.canvas_unwind();
    }
    ImGui::End();
    ui.end_frame();
    CHECK_MESSAGE(errors.count == 0, errors.first_message);
}

TEST_CASE("ui_piece: ImGuiUiBackend canvas.begin local_pointer drag, text metrics, unwind, and 20k primitives") {
    PieceDisplay ui;
    ImGuiErrorCounter errors;
    const caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();

    SUBCASE("canvas.begin local coordinates, transformed local_pointer drag/release delta, and hit caching") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        local tw_ui, th_ui = canvas.text_size("Hello", false)
        local tw_big, th_big = canvas.text_size("Hello", { mono = true, size = 24 })
        if tw_ui <= 0 or th_ui <= 0 or th_big <= th_ui then
            error("unexpected canvas.text_size metrics")
        end

        local inp = canvas.begin("vec_drag", 260, 160)
        canvas.rect_filled(0, 0, 260, 160, theme.deep)

        canvas.push_transform()
        canvas.translate(40, 20)
        canvas.scale(2.0, 2.0)
        local lp = canvas.local_pointer()
        canvas.circle_filled(25, 25, 12, theme.accent, { id = "knob" })
        canvas.text(25, 25, "K", theme.text, { mono = true, size = 12, align_x = 0.5, align_y = 0.5 })
        canvas.pop_transform()

        -- Also exercise canvas.image under canvas.begin and under rotation
        canvas.image(180, 10, 24, 24, { 0, 1, 1, 0 }, 2, 2, { colormap = "viridis", border = true })
        canvas.push_transform()
        canvas.translate(210, 100)
        canvas.rotate(0.4)
        canvas.image(-10, -10, 20, 20, { 1, 0, 0, 1 }, 2, 2, { colormap = "magma", border = true })
        canvas.pop_transform()

        local end_hit = canvas.finish()
        state.set("hit_prev", inp.hit or "none")
        state.set("hit_end", end_hit or "none")
        state.set("ptr", {
            inp.pressed and 1 or 0,
            inp.dragging and 1 or 0,
            inp.released and 1 or 0,
            inp.origin_x,
            inp.origin_y,
            inp.drag_x,
            inp.drag_y,
            lp.pressed and 1 or 0,
            lp.dragging and 1 or 0,
            lp.released and 1 or 0,
            lp.x,
            lp.y,
            lp.origin_x,
            lp.origin_y,
            lp.drag_x,
            lp.drag_y,
            inp.buttons_pressed.left and 1 or 0,
        })
    end,
}
)luau";

        caliper_ui::UiPanelHost host;
        host.set_piece("prog_vec_drag", "sha256:vec_drag", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        std::uint64_t frame_num = 0;
        auto run_frame = [&]() -> caliper_ui::UiPanelDrawOutput {
            ui.new_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
            ImGui::Begin("Vector Drag Host");
            caliper_ui::UiFrameInput input;
            input.frame = ++frame_num;
            const caliper_ui::UiPanelDrawOutput out =
                host.draw(ImVec2(20.0f, 30.0f), ImVec2(600.0f, 440.0f), input, look);
            ImGui::End();
            ui.end_frame();
            REQUIRE_MESSAGE(out.error.ok(), out.error.code << ": " << out.error.message);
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
        // Frame 1: park mouse away to obtain canvas origin.
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        const auto f1 = run_frame();
        REQUIRE(f1.widgets.size() == 1);
        const float rx = f1.widgets[0].rect[0];
        const float ry = f1.widgets[0].rect[1];
        CHECK(get_state(f1, "hit_end") == "none");

        // Knob center in local coords (25, 25) -> under translate(40, 20) + scale(2) -> canvas (90, 70).
        const float kx = rx + 90.0f;
        const float ky = ry + 70.0f;

        // Frame 2: hover over knob -> hit_end == "knob", hit_prev == "none".
        io.AddMousePosEvent(kx, ky);
        const auto f2 = run_frame();
        CHECK(get_state(f2, "hit_prev") == "none");
        CHECK(get_state(f2, "hit_end") == "knob");

        // Frame 3: press left on knob -> hit_prev == "knob", pressed == 1, dragging == 1, origin == (90, 70) / local (25, 25).
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        const auto f3 = run_frame();
        CHECK(get_state(f3, "hit_prev") == "knob");
        const auto p3 = get_state(f3, "ptr");
        CHECK(p3[0].get<double>() == 1.0);   // inp.pressed
        CHECK(p3[1].get<double>() == 1.0);   // inp.dragging
        CHECK(p3[2].get<double>() == 0.0);   // inp.released
        CHECK(p3[3].get<double>() == doctest::Approx(90.0));  // inp.origin_x
        CHECK(p3[4].get<double>() == doctest::Approx(70.0));  // inp.origin_y
        CHECK(p3[7].get<double>() == 1.0);   // lp.pressed
        CHECK(p3[8].get<double>() == 1.0);   // lp.dragging
        CHECK(p3[10].get<double>() == doctest::Approx(25.0)); // lp.x
        CHECK(p3[11].get<double>() == doctest::Approx(25.0)); // lp.y
        CHECK(p3[16].get<double>() == 1.0);  // buttons_pressed.left

        // Frame 4: drag +40, +20 screen px -> +20, +10 local units!
        io.AddMousePosEvent(kx + 40.0f, ky + 20.0f);
        const auto f4 = run_frame();
        const auto p4 = get_state(f4, "ptr");
        CHECK(p4[0].get<double>() == 0.0);   // inp.pressed false after press frame
        CHECK(p4[1].get<double>() == 1.0);   // inp.dragging
        CHECK(p4[5].get<double>() == doctest::Approx(40.0));  // inp.drag_x
        CHECK(p4[6].get<double>() == doctest::Approx(20.0));  // inp.drag_y
        CHECK(p4[10].get<double>() == doctest::Approx(45.0)); // lp.x
        CHECK(p4[11].get<double>() == doctest::Approx(35.0)); // lp.y
        CHECK(p4[14].get<double>() == doctest::Approx(20.0)); // lp.drag_x
        CHECK(p4[15].get<double>() == doctest::Approx(10.0)); // lp.drag_y

        // Frame 5: release -> inp.released == 1, dragging == 0, AND origin/drag deltas are PRESERVED!
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        const auto f5 = run_frame();
        const auto p5 = get_state(f5, "ptr");
        CHECK(p5[1].get<double>() == 0.0);   // inp.dragging false
        CHECK(p5[2].get<double>() == 1.0);   // inp.released true
        CHECK(p5[3].get<double>() == doctest::Approx(90.0));  // inp.origin_x preserved
        CHECK(p5[4].get<double>() == doctest::Approx(70.0));  // inp.origin_y preserved
        CHECK(p5[5].get<double>() == doctest::Approx(40.0));  // inp.drag_x preserved
        CHECK(p5[6].get<double>() == doctest::Approx(20.0));  // inp.drag_y preserved
        CHECK(p5[9].get<double>() == 1.0);   // lp.released true
        CHECK(p5[12].get<double>() == doctest::Approx(25.0)); // lp.origin_x preserved
        CHECK(p5[13].get<double>() == doctest::Approx(25.0)); // lp.origin_y preserved
        CHECK(p5[14].get<double>() == doctest::Approx(20.0)); // lp.drag_x preserved
        CHECK(p5[15].get<double>() == doctest::Approx(10.0)); // lp.drag_y preserved

        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("fault mid-canvas.begin unwinds ImDrawList clip stack cleanly with zero ImGui errors") {
        const std::string src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        canvas.begin("fault_vec", 200, 120)
        canvas.push_transform()
        canvas.translate(20, 20)
        canvas.rect_filled(0, 0, 50, 50, theme.accent, { id = "box" })
        error("mid-vector fault")
    end,
}
)luau";
        caliper_ui::UiPanelHost host;
        host.set_piece("prog_vec_fault", "sha256:vec_fault", src);
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().code << ": " << host.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 480.0f));
        ImGui::Begin("Vector Fault Host");
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiPanelDrawOutput out =
            host.draw(ImVec2(10.0f, 30.0f), ImVec2(580.0f, 460.0f), input, look);
        ImGui::End();
        ui.end_frame();

        CHECK(out.error_card);
        CHECK(out.error.code == caliper_codes::kProgramUiError);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }

    SUBCASE("20,000 vector primitives succeed in one frame") {
        const std::string ok_20k_src = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        canvas.begin("stress_20k", 300, 200)
        for i = 0, 19999 do
            local x = (i % 100) * 3
            local y = math.floor(i / 100)
            canvas.rect_filled(x, y, 2, 1, theme.accent)
        end
        canvas.finish()
    end,
}
)luau";
        caliper_ui::UiPanelHost host_20k;
        host_20k.set_piece("prog_vec_20k", "sha256:vec_20k", ok_20k_src);
        REQUIRE_MESSAGE(host_20k.diagnostic().ok(), host_20k.diagnostic().code << ": " << host_20k.diagnostic().message);

        ui.new_frame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(640.0f, 480.0f));
        ImGui::Begin("Vector 20k Host");
        caliper_ui::UiFrameInput input;
        const caliper_ui::UiPanelDrawOutput out_20k =
            host_20k.draw(ImVec2(10.0f, 30.0f), ImVec2(600.0f, 460.0f), input, look);
        ImGui::End();
        ImGui::Render();

        CHECK_FALSE(out_20k.error_card);
        CHECK_MESSAGE(out_20k.error.ok(), out_20k.error.code << ": " << out_20k.error.message);
        CHECK(out_20k.canvas_primitives_drawn == 20000);
        CHECK(ImGui::GetDrawData() != nullptr);
        CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
        CHECK_MESSAGE(errors.count == 0, errors.first_message);
    }
}
