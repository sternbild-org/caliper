// The panel under the pointer or the focus gets each input once, also while its next frame waits.
#include "runtime/interface_engine/ui_input.h"

#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"
#include "runtime/interface_engine/ui_replay.h"
#include "../../../../tests/support/interface_engine/panel_surface.h"
#include "../../../../tests/support/interface_engine/piece_display.h"

#include <doctest/doctest.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

using caliper_ui::test::drew_color;
using caliper_ui::test::PanelSurface;
using caliper_ui::test::PieceDisplay;
using caliper_ui::test::popup_clip;
using caliper_ui::test::wrote;

TEST_CASE("ui_piece: popup replay takes input above a neighboring piece") {
    PanelSurface surface;
    caliper_ui::UiPanelHost opener, sibling;
    opener.set_piece("popup", "popup", R"luau(
return { draw = function(_ctx: UiContext)
    local mode, changed = ui.combo("Mode", 1, {"One", "Two", "Three", "Four", "Five", "Six",
        "Seven", "Eight", "Nine", "Ten", "Eleven", "Twelve", "Thirteen", "Fourteen"})
    if changed then state.set("mode", mode) end
    if state.get("scan") then ui.scan_progress(1, 2) end
end }
)luau");
    sibling.set_piece("sibling", "sibling", R"luau(
return { draw = function(_ctx: UiContext)
    local w, h = ui.avail_size()
    if ui.button("Mode", w, h) then state.set("clicked", true) end
end }
)luau");
    REQUIRE_MESSAGE(opener.diagnostic().ok(), opener.diagnostic().message);
    REQUIRE_MESSAGE(sibling.diagnostic().ok(), sibling.diagnostic().message);

    constexpr float boundary = 66;
    caliper_ui::UiFrameInput input;
    bool scanning = false;
    auto draw = [&](ImVec2 pointer, bool down, bool hold_clipped = false) {
        surface.begin(pointer, down);
        ++input.frame;
        auto opener_input = input;
        if (scanning)
            opener_input.states["scan"] = true;
        if (hold_clipped) {
            opener_input.bound_sources = {{"slot", "input", caliper::SourceState::pending, {}}};
            ImGui::PushClipRect({0, boundary}, ImGui::GetIO().DisplaySize, true);
        }
        auto first = opener.draw({12, 12}, {260, boundary}, opener_input, {});
        if (hold_clipped)
            ImGui::PopClipRect();
        auto second = sibling.draw({12, boundary}, {300, 280}, input, {});
        surface.end();
        REQUIRE_MESSAGE(first.error.ok(), first.error.message);
        REQUIRE_MESSAGE(second.error.ok(), second.error.message);
        return std::array{first, second};
    };

    const auto initial = draw({3, 3}, false);
    REQUIRE(initial[0].widgets.size() == 1);
    const auto& combo = initial[0].widgets.front().rect;
    const ImVec2 at_combo(combo[0] + combo[2] * 0.25f, combo[1] + combo[3] * 0.5f);
    draw(at_combo, false);
    draw(at_combo, true);
    draw(at_combo, false);
    // Dear ImGui measures a new combo popup for one frame before it paints it.
    draw(at_combo, false);
    const ImRect clip = popup_clip();
    REQUIRE(clip.Max.y > boundary);
    CHECK(clip.Max.y <= ImGui::GetMainViewport()->Size.y);
    const ImVec2 at_option(clip.GetCenter().x, clip.GetCenter().y);
    REQUIRE(at_option.y > boundary);
    draw(at_option, false);
    SUBCASE("click selects above the neighboring piece") {
        const auto pressed = draw(at_option, true);
        const auto released = draw(at_option, false);
        CHECK((wrote(pressed[0], "mode") || wrote(released[0], "mode")));
        CHECK_FALSE(wrote(pressed[1], "clicked"));
        CHECK_FALSE(wrote(released[1], "clicked"));
    }
    SUBCASE("a passive middle press keeps the popup open") {
        auto& destination = *ImGui::GetCurrentContext();
        using Input = caliper_ui::UiPieceInput;
        const auto* owner = Input::popup_owner(destination);
        REQUIRE(owner != nullptr);
        const ImVec2 outside(430, 180);
        REQUIRE_FALSE(clip.Contains(outside));
        draw(outside, false);
        destination.IO.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
        draw(outside, false);
        CHECK(destination.IO.MouseClicked[ImGuiMouseButton_Middle]);
        CHECK(popup_clip().Contains(at_option));
        CHECK(Input::popup_owner(destination) == owner);

        destination.IO.AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
        draw(outside, false);
        CHECK(destination.IO.MouseReleased[ImGuiMouseButton_Middle]);
        CHECK(popup_clip().Contains(at_option));
        CHECK(Input::popup_owner(destination) == owner);

        destination.IO.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw(outside, false);
        CHECK(destination.IO.MouseClicked[ImGuiMouseButton_Right]);
        CHECK(popup_clip().GetHeight() <= 0.0f);
        CHECK(Input::popup_owner(destination) == nullptr);
    }
    SUBCASE("a held popup gives up input when its replay anchor is clipped") {
        const auto held = draw(at_option, false, true);
        CHECK(held[0].loading);
        CHECK_FALSE(held[0].kept_last_good_frame);
        CHECK(popup_clip().GetHeight() <= 0.0f);

        const auto pressed = draw(at_option, true, true);
        const auto released = draw(at_option, false, true);
        CHECK_FALSE(wrote(pressed[0], "mode"));
        CHECK_FALSE(wrote(released[0], "mode"));
        CHECK(wrote(released[1], "clicked"));
    }
    SUBCASE("a scan retires an outside-dismissed popup while the body stays held") {
        REQUIRE_FALSE(initial[1].widgets.empty());
        const auto& rect = initial[1].widgets.front().rect;
        const ImRect sibling_button({rect[0], rect[1]}, {rect[0] + rect[2], rect[1] + rect[3]});
        const ImVec2 outside((clip.Max.x + sibling_button.Max.x) / 2.0f, at_option.y);
        REQUIRE(sibling_button.Contains(outside));
        REQUIRE_FALSE(clip.Contains(outside));
        REQUIRE(sibling_button.Contains(at_option));

        auto& destination = *ImGui::GetCurrentContext();
        using Input = caliper_ui::UiPieceInput;
        const auto* popup_owner = Input::popup_owner(destination);
        REQUIRE(popup_owner != nullptr);
        const auto check_scan = [](const caliper_ui::UiPanelDrawOutput& out) {
            REQUIRE(out.loading);
            REQUIRE(out.kept_last_good_frame);
            CHECK(out.held_mark);
        };

        scanning = true;
        check_scan(draw(outside, false)[0]);
        REQUIRE(popup_clip().Contains(at_option));
        REQUIRE(Input::popup_owner(destination) == popup_owner);

        const auto dismissed = draw(outside, true);
        check_scan(dismissed[0]);
        CHECK(popup_clip().GetHeight() <= 0.0f);
        CHECK(Input::popup_owner(destination) == nullptr);
        CHECK(Input::pointer_owner(destination) == popup_owner);
        CHECK_FALSE(wrote(dismissed[1], "clicked"));

        const auto released = draw(outside, false);
        check_scan(released[0]);
        CHECK(Input::pointer_owner(destination) == popup_owner);
        CHECK_FALSE(wrote(released[1], "clicked"));

        check_scan(draw(at_option, false)[0]);
        const auto next_press = draw(at_option, true);
        check_scan(next_press[0]);
        CHECK_FALSE(wrote(next_press[1], "clicked"));
        const auto next_release = draw(at_option, false);
        check_scan(next_release[0]);
        CHECK(wrote(next_release[1], "clicked"));
        CHECK(popup_clip().GetHeight() <= 0.0f);
    }
}

TEST_CASE("ui_piece: a held source dismisses a popup and keeps the next click") {
    PanelSurface surface;
    auto& destination = *ImGui::GetCurrentContext();
    destination.IO.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    caliper_ui::UiPanelHost host;
    host.set_piece("source_hold", "source_hold", R"luau(
return { draw = function(_ctx: UiContext)
    ui.combo("Mode", 1, {"One", "Two", "Three"})
    if ui.button("Action", 120, 36) then state.set("clicked", true) end
    canvas.begin("mark", 60, 40)
    canvas.rect_filled(0, 0, 50, 30, 0xFF228844)
    canvas.finish()
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

    caliper_ui::UiFrameInput input;
    ImVec2 pointer{3, 3};
    const auto draw = [&](bool down = false) {
        surface.begin(pointer, down);
        ++input.frame;
        const auto frame = host.draw({12, 12}, {300, 230}, input, {});
        surface.end();
        REQUIRE_MESSAGE(frame.error.ok(), frame.error.message);
        return frame;
    };

    const auto initial = draw();
    const auto widget_point = [&](std::string_view label, float width_fraction) {
        const auto widget = std::find_if(initial.widgets.begin(), initial.widgets.end(),
            [&](const auto& item) { return item.label == label; });
        REQUIRE(widget != initial.widgets.end());
        const auto& rect = widget->rect;
        return ImVec2{rect[0] + rect[2] * width_fraction, rect[1] + rect[3] / 2};
    };
    const ImVec2 at_action = widget_point("Action", 0.5f);
    pointer = widget_point("Mode", 0.25f);
    draw();
    draw(true);
    draw();
    const auto visible = draw();
    REQUIRE(visible.source_gate.total == 0);
    const ImRect popup = popup_clip();
    REQUIRE(popup.GetWidth() > 0.0f);
    REQUIRE(popup.GetHeight() > 0.0f);

    ImGuiContext* piece = nullptr;
    {
        const caliper_ui::UiPieceContextScope current(host);
        piece = ImGui::GetCurrentContext();
    }
    REQUIRE(piece->OpenPopupStack.Size == 1);
    auto* const restore_window = piece->OpenPopupStack.back().RestoreNavWindow;
    const int private_frame = piece->FrameCount;
    using Input = caliper_ui::UiPieceInput;
    const auto* popup_owner = Input::popup_owner(destination);
    REQUIRE(popup_owner != nullptr);

    input.bound_sources = {{"source", "slot", caliper::SourceState::pending, 1}};
    const auto check_held = [&](const caliper_ui::UiPanelDrawOutput& frame) {
        REQUIRE(frame.loading);
        REQUIRE(frame.kept_last_good_frame);
        CHECK_FALSE(frame.source_gate.complete());
        CHECK(frame.frames == visible.frames);
        CHECK(piece->FrameCount == private_frame);
        CHECK(frame.state_writes.empty());
        CHECK(drew_color(0xFF228844u));
    };
    pointer = popup.GetCenter();
    check_held(draw());
    REQUIRE(popup_clip().Contains(pointer));
    REQUIRE(Input::popup_owner(destination) == popup_owner);
    REQUIRE(Input::popup_owns_pointer(destination));

    SUBCASE("an outside press closes the source popup") {
        pointer = {430, 180};
        REQUIRE_FALSE(popup.Contains(pointer));
        check_held(draw(true));
        CHECK(Input::pointer_owner(destination) == popup_owner);
        CHECK(popup_clip().GetHeight() <= 0.0f);
        CHECK(Input::popup_owner(destination) == nullptr);
        check_held(draw());
        CHECK(Input::pointer_owner(destination) == popup_owner);
    }
    SUBCASE("Escape closes the source popup") {
        REQUIRE(restore_window != nullptr);
        REQUIRE(piece->NavWindow == piece->OpenPopupStack.back().Window);
        destination.IO.AddKeyEvent(ImGuiKey_Escape, true);
        check_held(draw());
        CHECK(piece->NavWindow == restore_window);
        CHECK(popup_clip().GetHeight() <= 0.0f);
        CHECK(Input::popup_owner(destination) == nullptr);
        destination.IO.AddKeyEvent(ImGuiKey_Escape, false);
        check_held(draw());
    }
    CHECK(piece->OpenPopupStack.empty());

    pointer = at_action;
    check_held(draw());
    CHECK_FALSE(Input::popup_owns_pointer(destination));
    check_held(draw(true));
    check_held(draw());
    input.bound_sources.front().state = caliper::SourceState::ready;
    // A script frame takes the input of one display frame, and the wait had less than ten.
    int clicks = 0;
    for (int frame = 0; frame < 10; ++frame) clicks += wrote(draw(), "clicked");
    CHECK(clicks == 1);
    CHECK(piece->OpenPopupStack.empty());
}

TEST_CASE("ui_piece: a passive middle press preserves text and the next left click") {
    PanelSurface surface;
    caliper_ui::UiPanelHost editor, passive;
    editor.set_piece("middle editor", "middle editor", R"luau(
return { draw = function(_ctx: UiContext)
    local name, changed = ui.input_text("Name", "")
    if changed then state.set("name", name) end
    if ui.button("Action", 120, 36) then state.set("clicked", true) end
end }
)luau");
    passive.set_piece("middle passive", "middle passive", R"luau(
return { draw = function(_ctx: UiContext) ui.text("Passive content") end }
)luau");
    REQUIRE_MESSAGE(editor.diagnostic().ok(), editor.diagnostic().message);
    REQUIRE_MESSAGE(passive.diagnostic().ok(), passive.diagnostic().message);

    caliper_ui::UiFrameInput input;
    const auto draw = [&](ImVec2 pointer, bool down = false) {
        surface.begin(pointer, down);
        ++input.frame;
        const auto shown = editor.draw({12, 12}, {260, 190}, input, {});
        const auto other = passive.draw({280, 12}, {510, 190}, input, {});
        surface.end();
        REQUIRE_MESSAGE(shown.error.ok(), shown.error.message);
        REQUIRE_MESSAGE(other.error.ok(), other.error.message);
        return shown;
    };
    const auto initial = draw({3, 3});
    REQUIRE(initial.widgets.size() == 2);
    const auto center = [](const auto& widget) {
        const auto& r = widget.rect;
        return ImVec2(r[0] + r[2] / 2.0f, r[1] + r[3] / 2.0f);
    };
    const auto field = center(initial.widgets[0]);
    const auto button = center(initial.widgets[1]);
    const ImVec2 passive_point(350, 120);
    draw(field);
    draw(field, true);
    draw(field);

    auto& io = ImGui::GetIO();
    io.AddInputCharacter(0x00e9);
    const auto before = draw(field);
    REQUIRE(before.state_writes.size() == 1);
    CHECK(before.state_writes.front().value == u8"\u00e9");
    draw(passive_point);
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
    draw(passive_point);
    CHECK(io.MouseClicked[ImGuiMouseButton_Middle]);
    CHECK(io.WantTextInput);
    {
        const caliper_ui::UiPieceContextScope scope(passive);
        CHECK(ImGui::GetIO().MouseDown[ImGuiMouseButton_Middle]);
        CHECK(ImGui::GetCurrentContext()->ActiveId == 0);
    }
    io.AddInputCharacter(0x00f6);
    const auto after = draw(passive_point);
    REQUIRE(after.state_writes.size() == 1);
    CHECK(after.state_writes.front().id == "name");
    CHECK(after.state_writes.front().value == u8"\u00e9\u00f6");

    draw(button);
    const auto press = draw(button, true);
    CHECK_FALSE(wrote(press, "clicked"));
    {
        const caliper_ui::UiPieceContextScope scope(editor);
        CHECK(ImGui::GetIO().MouseDown[ImGuiMouseButton_Left]);
        CHECK_FALSE(ImGui::GetIO().MouseDown[ImGuiMouseButton_Middle]);
    }
    CHECK(wrote(draw(button), "clicked"));
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
    CHECK_FALSE(wrote(draw(button), "clicked"));
    {
        const caliper_ui::UiPieceContextScope scope(passive);
        CHECK(ImGui::GetIO().MouseReleased[ImGuiMouseButton_Middle]);
    }
}

TEST_CASE("ui_piece: a body wheel event selects one scrolling window") {
    // A neighboring ordinary button keeps its release while the hovered body scrolls.
    PanelSurface surface;
    caliper_ui::UiPanelHost host, neighbor;
    host.set_piece("scroll", "scroll", R"luau(
return { draw = function(_ctx: UiContext)
    for i = 1, 24 do ui.text("Line " .. tostring(i)) end
end }
)luau");
    neighbor.set_piece("wheel neighbor", "wheel neighbor", R"luau(
return { draw = function(_ctx: UiContext)
    if ui.button("Hold", 120, 36) then state.set("clicked", true) end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    REQUIRE_MESSAGE(neighbor.diagnostic().ok(), neighbor.diagnostic().message);
    caliper_ui::UiFrameInput input;
    ImVec2 pointer{140, 100};
    bool down = false;
    bool neighbor_clicked = false;
    bool host_claimed_wheel = false;
    const auto draw = [&] {
        surface.begin(pointer, down);
        const auto& destination = *ImGui::GetCurrentContext();
        host_claimed_wheel = destination.IO.MouseWheel == 0.0f &&
            std::any_of(destination.InputEventsTrail.begin(), destination.InputEventsTrail.end(),
                [](const ImGuiInputEvent& event) { return event.Type == ImGuiInputEventType_MouseWheel; });
        ImGui::SetCursorScreenPos({8, 8});
        ImGui::SetNextWindowContentSize({0, 500});
        ImGui::BeginChild("Scrollable host", {330, 235});
        const float host_scroll = ImGui::GetScrollY();
        ++input.frame;
        const auto out = host.draw({12, 12}, {310, 190}, input, {});
        float piece_scroll = 0.0f;
        float piece_scroll_max = 0.0f;
        {
            caliper_ui::UiPieceContextScope piece(host);
            for (const auto* window : ImGui::GetCurrentContext()->Windows) {
                if (window->Active && std::string_view(window->Name).find("##ui_piece_body") != std::string_view::npos) {
                    piece_scroll = window->Scroll.y;
                    piece_scroll_max = window->ScrollMax.y;
                }
            }
        }
        ImGui::EndChild();
        caliper_ui::UiFrameInput neighbor_input;
        neighbor_input.frame = input.frame;
        const auto right = neighbor.draw({350, 12}, {505, 190}, neighbor_input, {});
        REQUIRE_MESSAGE(right.error.ok(), right.error.message);
        neighbor_clicked = wrote(right, "clicked");
        surface.end();
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return std::array{host_scroll, piece_scroll, piece_scroll_max};
    };
    draw();
    const auto initial = draw();
    CHECK(initial[0] == 0.0f);
    CHECK(initial[1] == 0.0f);
    CHECK(initial[2] > 0.0f);

    using Input = caliper_ui::UiPieceInput;
    auto& destination = *ImGui::GetCurrentContext();
    pointer = {405, 38};
    draw();
    down = true;
    draw();
    const Input* owner = Input::pointer_owner(destination);
    REQUIRE(owner != nullptr);
    {
        const caliper_ui::UiPieceContextScope scope(neighbor);
        REQUIRE_NE(ImGui::GetCurrentContext()->ActiveId, 0);
    }
    pointer = {140, 100};
    draw();
    REQUIRE(Input::pointer_owner(destination) == owner);
    REQUIRE(destination.WheelingWindow == nullptr);
    {
        const caliper_ui::UiPieceContextScope scope(host);
        REQUIRE(ImGui::GetCurrentContext()->WheelingWindow == nullptr);
    }

    ImGui::GetIO().AddMouseWheelEvent(0, -1);
    const auto scrolled = draw();
    CAPTURE(scrolled[0]);
    CAPTURE(scrolled[1]);
    CHECK(scrolled[0] == 0.0f);
    CHECK(scrolled[1] > 0.0f);
    CHECK(host_claimed_wheel);
    CHECK(Input::pointer_owner(destination) == owner);
    CHECK_FALSE(neighbor_clicked);
    {
        const caliper_ui::UiPieceContextScope scope(host);
        CHECK_FALSE(ImGui::IsMousePosValid());
        CHECK(ImGui::GetCurrentContext()->InputEventsQueue.empty());
    }
    down = false;
    draw();
    CHECK(Input::pointer_owner(destination) == owner);
    CHECK_FALSE(neighbor_clicked);
}

TEST_CASE("ui_piece: the wheel lock follows motion across the panel boundary") {
    PanelSurface surface;
    caliper_ui::UiPanelHost piece;
    piece.set_piece("scroll edge", "scroll edge", R"luau(
return { draw = function(_ctx: UiContext)
    local w, h = ui.avail_size()
    ui.scroll("WheelScroll", w, h, function()
        for i = 1, 36 do ui.text("Line " .. tostring(i)) end
    end)
end }
)luau");
    REQUIRE_MESSAGE(piece.diagnostic().ok(), piece.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.flush_padding = true;
    const ImVec2 inside{210, 100};
    const ImVec2 near_chrome{206, 100};
    const ImVec2 far_chrome{100, 100};
    const float drag_threshold = ImGui::GetIO().MouseDragThreshold;
    bool check_hold = false;
    REQUIRE(inside.x - near_chrome.x <= drag_threshold);
    REQUIRE(inside.x - far_chrome.x > drag_threshold);

    const auto draw = [&](ImVec2 pointer) {
        surface.begin(pointer, false);
        ImGui::SetCursorScreenPos({8, 8});
        ImGui::SetNextWindowContentSize({0, 700});
        ImGui::BeginChild("Host scroll", {200, 250});
        const float host_scroll = ImGui::GetScrollY();
        ImGui::EndChild();
        ++input.frame;
        const auto out = piece.draw({208, 8}, {470, 258}, input, {});
        float piece_scroll = 0;
        {
            const caliper_ui::UiPieceContextScope scope(piece);
            for (const auto* window : ImGui::GetCurrentContext()->Windows)
                if (window->Active && std::string_view(window->Name).find("WheelScroll") != std::string_view::npos)
                    piece_scroll = window->Scroll.y;
        }
        surface.end();
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        if (check_hold) {
            CHECK(out.loading);
            CHECK(out.kept_last_good_frame);
        }
        return std::array{host_scroll, piece_scroll};
    };
    const auto wheel = [&](ImVec2 pointer) {
        ImGui::GetIO().AddMouseWheelEvent(0, -1);
        return draw(pointer);
    };

    draw(inside);
    const auto initial = draw(inside);
    CHECK(initial[0] == 0);
    CHECK(initial[1] == 0);
    const auto locked = wheel(inside);
    REQUIRE(locked[1] > 0);
    CHECK(locked[0] == 0);

    draw(near_chrome);
    CHECK(caliper_ui::UiPieceInput::pointer_owner(*ImGui::GetCurrentContext()) == nullptr);
    const auto crossed = wheel(near_chrome);
    CHECK(crossed[0] == 0);
    CHECK(crossed[1] > locked[1]);

    const auto begin_hold = [&] {
        float remaining = 0.0f;
        {
            const caliper_ui::UiPieceContextScope scope(piece);
            remaining = ImGui::GetCurrentContext()->WheelingWindowReleaseTimer;
        }
        REQUIRE(remaining > 0.0f);
        check_hold = true;
        input.bound_sources = {{"slot", "input", caliper::SourceState::pending, 1}};
        return remaining;
    };
    SUBCASE("original wheel duration elapses while the frame is held") {
        const float remaining = begin_hold();
        // Dear ImGui counts the release timer down by DeltaTime on each frame.
        const int frames = static_cast<int>(std::ceil(remaining / ImGui::GetIO().DeltaTime));
        for (int i = 0; i < frames; ++i)
            draw(near_chrome);
        const auto unlocked = wheel(near_chrome);
        CHECK(unlocked[0] > 0);
        CHECK(unlocked[1] == crossed[1]);
    }
    SUBCASE("motion ends the held wheel lock before its original duration") {
        const double expires = ImGui::GetTime() + begin_hold();
        draw(far_chrome);
        draw(near_chrome);
        REQUIRE(ImGui::GetTime() + ImGui::GetIO().DeltaTime < expires);
        const auto unlocked = wheel(near_chrome);
        CHECK(unlocked[0] > 0);
        CHECK(unlocked[1] == crossed[1]);
    }
}

TEST_CASE("ui_piece: a first image upload preserves the host press") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host;
    host.set_piece("upload", "upload", R"luau(
return { draw = function(ctx: UiContext)
    local image = sources.tensor("image")
    if image then ui.image("Image", image, { width = 256, height = 256, min = 0, max = 1 }) end
    state.set("frame", ctx.frame)
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.bound_sources = {{"slot", "image", caliper::SourceState::ready, 1}};
    input.tensors["image"] = {{256, 256}, "f64", std::vector<double>(256 * 256, 0.5)};
    const ImVec2 pointer{315, 85};
    surface.begin(pointer, false);
    surface.end();

    surface.begin(pointer, true);
    ++input.frame;
    const auto pending = host.draw({12, 12}, {460, 295}, input, {});
    CHECK(ImGui::GetCurrentContext()->IO.MouseClicked[ImGuiMouseButton_Left]);
    CHECK(ImGui::IsMouseClicked(ImGuiMouseButton_Left));
    surface.end();
    REQUIRE(pending.loading);
    CHECK(pending.state_writes.empty());
    CHECK(caliper_ui::UiPieceInput::pointer_owner(*ImGui::GetCurrentContext()) == nullptr);

    surface.begin(pointer, false);
    ++input.frame;
    const auto shown = host.draw({12, 12}, {460, 295}, input, {});
    surface.end();
    REQUIRE(shown.error.ok());
    REQUIRE_FALSE(shown.loading);
    REQUIRE(shown.state_writes.size() == 1);
    CHECK(shown.state_writes.front().value == 1);
}

TEST_CASE("ui_piece: an error card releases text and IME capture") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host;
    host.set_piece("editor", "editor", R"luau(
return { draw = function(ctx: UiContext)
    if ctx.frame == 5 then error("private editor failed") end
    local text, changed = ui.input_text("Name", "")
    if changed then state.set("name", text) end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

    caliper_ui::UiFrameInput input;
    auto draw = [&](ImVec2 pointer, bool down) {
        surface.begin(pointer, down);
        ++input.frame;
        auto out = host.draw({12, 12}, {480, 260}, input, {});
        surface.end();
        return out;
    };

    const auto initial = draw({3, 3}, false);
    REQUIRE(initial.widgets.size() == 1);
    const auto& field = initial.widgets.front().rect;
    const ImVec2 at_field(field[0] + field[2] / 4, field[1] + field[3] / 2);
    draw(at_field, false);
    draw(at_field, true);
    ImGui::GetIO().AddInputCharacter(0x00e9);
    const auto typed = draw(at_field, false);
    REQUIRE(typed.state_writes.size() == 1);
    CHECK(typed.state_writes[0].id == "name");
    CHECK(typed.state_writes[0].value == u8"\u00e9");
    REQUIRE_FALSE(surface.ime_requests.empty());
    CHECK(surface.ime_requests.back().WantTextInput);

    const auto failed = draw(at_field, false);
    REQUIRE(failed.error_card);
    CHECK_FALSE(ImGui::GetIO().WantTextInput);
    CHECK_FALSE(surface.ime_requests.back().WantTextInput);
    CHECK_FALSE(surface.ime_requests.back().WantVisible);
}

TEST_CASE("ui_piece: clipped replay releases private input and preserves script output") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host;
    host.set_piece("hidden", "hidden", R"luau(
return { draw = function(ctx: UiContext)
    ui.input_text("Name", "")
    canvas.begin("mark", 60, 40)
    canvas.rect_filled(0, 0, 50, 30, 0xFF228844)
    canvas.finish()
    if state.get("upload") then
        local image = sources.tensor("image")
        if image then ui.image("Image", image, { width = 256, height = 256, min = 0, max = 1 }) end
    end
    state.set("frame", ctx.frame)
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

    caliper_ui::UiFrameInput input;
    ImGuiWindow* body = nullptr;
    const auto draw = [&](ImVec2 pointer, bool down, bool clipped = false) {
        surface.begin(pointer, down);
        if (clipped)
            ImGui::PushClipRect({0, 290}, ImGui::GetIO().DisplaySize, true);
        ++input.frame;
        const auto out = host.draw({12, 12}, {410, 275}, input, {});
        if (!body) {
            const auto& children = ImGui::GetCurrentWindow()->DC.ChildWindows;
            REQUIRE(children.Size == 1);
            body = children.front();
        }
        if (clipped)
            ImGui::PopClipRect();
        surface.end();
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return out;
    };
    const auto initial = draw({3, 3}, false);
    REQUIRE_FALSE(initial.widgets.empty());
    const auto& field = initial.widgets.front().rect;
    const ImVec2 at_field(field[0] + field[2] / 4, field[1] + field[3] / 2);
    draw(at_field, false);
    draw(at_field, true);
    REQUIRE(drew_color(0xFF228844u));
    REQUIRE(ImGui::GetIO().WantTextInput);
    REQUIRE(body->DC.NavLayersActiveMask != 0);
    REQUIRE(caliper_ui::UiPieceInput::keyboard_captured(*ImGui::GetCurrentContext()));
    REQUIRE_FALSE(surface.ime_requests.empty());
    REQUIRE(surface.ime_requests.back().WantTextInput);

    const auto check_clipped = [&](std::uint64_t source_frame) {
        const auto hidden = draw(at_field, false, true);
        CHECK_FALSE(hidden.loading);
        REQUIRE(hidden.state_writes.size() == 1);
        CHECK(hidden.state_writes.front().id == "frame");
        CHECK(hidden.state_writes.front().value == source_frame);
        CHECK_FALSE(drew_color(0xFF228844u));
        CHECK(body->DC.NavLayersActiveMask == 0);
        CHECK_FALSE(ImGui::GetIO().WantTextInput);
        CHECK_FALSE(caliper_ui::UiPieceInput::keyboard_captured(*ImGui::GetCurrentContext()));
        CHECK_FALSE(surface.ime_requests.back().WantTextInput);
        CHECK_FALSE(surface.ime_requests.back().WantVisible);
    };
    SUBCASE("immediate frame") { check_clipped(input.frame + 1); }
    SUBCASE("ready pending frame") {
        input.states["upload"] = true;
        input.bound_sources = {{"input", "image", caliper::SourceState::ready, 1}};
        input.tensors["image"] = {{256, 256}, "f64", std::vector<double>(256 * 256, 0.5)};
        const auto waiting = draw(at_field, false);
        REQUIRE(waiting.loading);
        CHECK(waiting.state_writes.empty());
        check_clipped(input.frame);
    }
}

TEST_CASE("ui_piece: a loading placeholder cannot capture a press for its first frame") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host;
    host.set_piece("loading", "loading", R"luau(
return { draw = function(_ctx: UiContext)
    local w, h = ui.avail_size()
    if ui.button("Press", w, h) then state.set("pressed", true) end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    input.bound_sources = {{"slot", "input", caliper::SourceState::pending, 1}};
    const auto draw = [&](bool down) {
        surface.begin({140, 85}, down);
        ++input.frame;
        const auto result = host.draw({12, 12}, {340, 255}, input, {});
        surface.end();
        REQUIRE_MESSAGE(result.error.ok(), result.error.message);
        return result;
    };

    const auto waiting = draw(false);
    REQUIRE(waiting.loading);
    CHECK_FALSE(waiting.kept_last_good_frame);
    const auto pressed = draw(true);
    REQUIRE(pressed.loading);
    CHECK(caliper_ui::UiPieceInput::pointer_owner(*ImGui::GetCurrentContext()) == nullptr);

    input.bound_sources.front().state = caliper::SourceState::ready;
    const auto first = draw(true);
    REQUIRE_FALSE(first.loading);
    REQUIRE_FALSE(first.widgets.empty());
    CHECK_FALSE(wrote(first, "pressed"));
    CHECK_FALSE(wrote(draw(false), "pressed"));
    draw(true);
    CHECK(wrote(draw(false), "pressed"));
}

TEST_CASE("ui_piece: keyboard navigation enters and leaves the piece body") {
    PanelSurface surface;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    caliper_ui::UiPanelHost host;
    host.set_piece("keyboard", "keyboard", R"luau(
return { draw = function(_ctx: UiContext)
    local text, changed = ui.input_text("Name", "")
    if changed then state.set("name", text) end
    if state.get("upload") then
        local image = sources.tensor("image")
        if image then ui.image("Image", image, { width = 256, height = 256, min = 0, max = 1 }) end
    end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    ImGuiID before = 0, body = 0, after = 0;
    const auto draw = [&](bool focus_before = false, bool upload = true) {
        surface.begin({-FLT_MAX, -FLT_MAX}, false);
        if (focus_before)
            ImGui::SetKeyboardFocusHere();
        ImGui::Button("Before");
        before = ImGui::GetItemID();
        ++input.frame;
        const auto out = host.draw({12, 50}, {350, 230}, input, {});
        body = ImGui::GetItemID();
        ImGui::SetCursorScreenPos({12, 242});
        ImGui::Button("After");
        after = ImGui::GetItemID();
        surface.end(upload);
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return out;
    };
    const auto press = [&](ImGuiKey key) {
        ImGui::GetIO().AddKeyEvent(key, true);
        draw();
        ImGui::GetIO().AddKeyEvent(key, false);
        draw();
    };
    draw(true);
    draw();
    REQUIRE(ImGui::GetCurrentContext()->NavId == before);
    ImGui::SetNavCursorVisible(true);
    press(ImGuiKey_Tab);
    REQUIRE(ImGui::GetCurrentContext()->NavId == body);
    press(ImGuiKey_Enter);
    press(ImGuiKey_Enter);

    ImGui::GetIO().AddInputCharacter(0x00e9);
    const auto typed = draw();
    REQUIRE(typed.state_writes.size() == 1);
    CHECK(typed.state_writes.front().id == "name");
    CHECK(typed.state_writes.front().value == u8"\u00e9");

    SUBCASE("immediate navigation exit") {
        press(ImGuiKey_Escape);
        press(ImGuiKey_Escape);
        CHECK(ImGui::GetCurrentContext()->NavId == body);
        press(ImGuiKey_Tab);
        CHECK(ImGui::GetCurrentContext()->NavId == after);
    }
    SUBCASE("ready upload presents the navigation exit") {
        press(ImGuiKey_Escape);
        ImGuiWindow* focused_piece = ImGui::GetCurrentContext()->NavWindow;
        REQUIRE(focused_piece != nullptr);
        REQUIRE((focused_piece->Flags & ImGuiWindowFlags_ChildWindow) != 0);

        input.states["upload"] = true;
        input.bound_sources = {{"slot", "image", caliper::SourceState::ready, 1}};
        input.tensors["image"] = {{256, 256}, "f64", std::vector<double>(256 * 256, 0.5)};
        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
        const auto pending = draw(false, false);
        REQUIRE(pending.loading);
        REQUIRE(pending.kept_last_good_frame);
        CHECK(ImGui::GetCurrentContext()->NavWindow == focused_piece);

        ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
        const auto held = draw(false, true);
        REQUIRE(held.loading);
        REQUIRE(held.kept_last_good_frame);
        CHECK(ImGui::GetCurrentContext()->NavWindow == focused_piece);

        const auto shown = draw();
        REQUIRE_FALSE(shown.loading);
        CHECK(ImGui::GetCurrentContext()->NavWindow != focused_piece);
        CHECK(ImGui::GetCurrentContext()->NavId == body);
    }
}

TEST_CASE("ui_piece: the first press reaches a new body or its covering host item") {
    PanelSurface surface;
    caliper_ui::UiPanelHost first, second;
    first.set_piece("first", "first", R"luau(
return { draw = function(_ctx: UiContext) ui.text("Existing panel") end }
)luau");
    second.set_piece("second", "second", R"luau(
return { draw = function(_ctx: UiContext)
    local w, h = ui.avail_size()
    if ui.button("Press", w, h) then state.set("clicked", true) end
end }
)luau");
    REQUIRE_MESSAGE(first.diagnostic().ok(), first.diagnostic().message);
    REQUIRE_MESSAGE(second.diagnostic().ok(), second.diagnostic().message);

    caliper_ui::UiFrameInput input;
    bool chrome_clicked = false;
    const ImVec2 pointer{320, 80};
    auto draw = [&](bool show_second, bool down, bool cover) {
        surface.begin(pointer, down);
        if (cover) {
            ImGui::SetCursorScreenPos({260, 20});
            chrome_clicked |= ImGui::InvisibleButton("Host action", {180, 140}, ImGuiButtonFlags_PressedOnClick);
        }
        ++input.frame;
        const auto left = first.draw({12, 12}, {230, 220}, input, {});
        CHECK(left.error.ok());
        caliper_ui::UiPanelDrawOutput right;
        if (show_second) right = second.draw({250, 12}, {500, 220}, input, {});
        surface.end();
        CHECK(right.error.ok());
        return right;
    };

    SUBCASE("body owns the first press through its release") {
        draw(false, false, false);
        draw(true, true, false);
        const auto released = draw(true, false, false);
        CHECK(wrote(released, "clicked"));
    }

    SUBCASE("host chrome over the body owns the first press") {
        draw(false, false, true);
        const auto pressed = draw(true, true, true);
        const auto released = draw(true, false, true);
        CHECK(chrome_clicked);
        CHECK_FALSE(wrote(pressed, "clicked"));
        CHECK_FALSE(wrote(released, "clicked"));
    }
}

TEST_CASE("ui_piece: the first piece does not receive a press that began in host chrome") {
    PanelSurface surface;
    caliper_ui::UiPanelHost piece;
    piece.set_piece("first", "first", R"luau(
return { draw = function(_ctx: UiContext)
    local w, h = ui.avail_size()
    if ui.button("Press", w, h) then state.set("clicked", true) end
end }
)luau");
    REQUIRE_MESSAGE(piece.diagnostic().ok(), piece.diagnostic().message);

    caliper_ui::UiFrameInput input;
    const auto chrome = [] {
        ImGui::SetCursorScreenPos({12, 12});
        ImGui::InvisibleButton("Host drag", {160, 140});
    };
    const ImVec2 chrome_point{52, 72};
    const ImVec2 piece_point{320, 72};
    surface.begin(chrome_point, false);
    chrome();
    surface.end();
    surface.begin(chrome_point, true);
    chrome();
    CHECK(ImGui::IsItemActive());
    surface.end();

    const auto draw = [&](bool down) {
        surface.begin(piece_point, down);
        chrome();
        ++input.frame;
        const auto result = piece.draw({250, 12}, {500, 220}, input, {});
        surface.end();
        CHECK(result.error.ok());
        return result;
    };
    const auto held = draw(true);
    CHECK_FALSE(wrote(held, "clicked"));
    const auto released = draw(false);
    CHECK_FALSE(wrote(released, "clicked"));
    const auto pressed = draw(true);
    CHECK_FALSE(wrote(pressed, "clicked"));
    CHECK(wrote(draw(false), "clicked"));
}

TEST_CASE("ui_piece: the cursor follows an owned drag across host chrome") {
    PanelSurface surface;
    caliper_ui::UiPanelHost piece;
    piece.set_piece("cursor", "cursor", R"luau(
return { draw = function(_ctx: UiContext)
    local w, h = ui.avail_size()
    ui.button("Drag", w, h)
end }
)luau");
    REQUIRE_MESSAGE(piece.diagnostic().ok(), piece.diagnostic().message);

    caliper_ui::UiFrameInput input;
    const ImVec2 chrome_point{55, 70};
    const ImVec2 piece_point{330, 70};
    const auto draw = [&](ImVec2 pointer, bool down) {
        surface.begin(pointer, down);
        ImGui::SetCursorScreenPos({12, 12});
        ImGui::InvisibleButton("Host resize", {160, 140});
        if (pointer.x < 172)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        ++input.frame;
        const auto out = piece.draw({250, 12}, {500, 220}, input, {});
        surface.end();
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
    };
    const auto check_owned_cursor = [&] {
        const auto* owner = caliper_ui::UiPieceInput::pointer_owner(*ImGui::GetCurrentContext());
        CHECK(owner == &piece.piece_input());
        const auto destination_cursor = ImGui::GetMouseCursor();
        const caliper_ui::UiPieceContextScope scope(piece);
        REQUIRE(ImGui::GetMouseCursor() != ImGuiMouseCursor_ResizeEW);
        CHECK(destination_cursor == ImGui::GetMouseCursor());
    };
    draw(chrome_point, false);
    CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
    draw(piece_point, false);
    draw(piece_point, true);
    draw(chrome_point, true);
    check_owned_cursor();
    draw(chrome_point, false);
    check_owned_cursor();
    draw(chrome_point, false);
    CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
}

TEST_CASE("ui_piece: keyboard activation follows a piece button click") {
    PanelSurface surface;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    caliper_ui::UiPanelHost host;
    host.set_piece("focus", "focus", R"luau(
return { draw = function(_ctx: UiContext)
    if ui.button("Piece action", 120, 30) then state.set("piece", true) end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    caliper_ui::UiFrameInput input;
    ImGuiID host_button = 0, body = 0;
    int host_clicks = 0;
    const auto draw = [&](ImVec2 pointer, bool down, bool focus_host = false) {
        surface.begin(pointer, down);
        if (focus_host)
            ImGui::SetKeyboardFocusHere();
        host_clicks += ImGui::Button("Host action");
        host_button = ImGui::GetItemID();
        ++input.frame;
        const auto out = host.draw({12, 50}, {350, 230}, input, {});
        body = ImGui::GetItemID();
        surface.end();
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return out;
    };
    const auto initial = draw({-FLT_MAX, -FLT_MAX}, false, true);
    REQUIRE(initial.widgets.size() == 1);
    const auto& button = initial.widgets.front().rect;
    const ImVec2 at_button(button[0] + button[2] / 2, button[1] + button[3] / 2);
    draw(at_button, false);
    REQUIRE(ImGui::GetCurrentContext()->NavId == host_button);
    host_clicks = 0;
    draw(at_button, true);
    CHECK(wrote(draw(at_button, false), "piece"));
    REQUIRE(ImGui::GetCurrentContext()->NavWindow != nullptr);
    CHECK(ImGui::GetCurrentContext()->NavWindow->ChildId == body);
    {
        caliper_ui::UiPieceContextScope piece(host);
        ImGui::SetNavCursorVisible(true);
    }
    ImGui::SetNavCursorVisible(true);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
    const auto activated = draw(at_button, false);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
    const auto released = draw(at_button, false);
    CHECK((wrote(activated, "piece") || wrote(released, "piece")));
    CHECK(host_clicks == 0);
}

TEST_CASE("ui_piece: a held upload dismisses a popup without clicking its sibling") {
    PanelSurface surface;
    caliper_ui::UiPanelHost opener, sibling;
    opener.set_piece("held_popup", "held_popup", R"luau(
local function draw_mark(upload)
    canvas.begin("mark", 60, 40)
    canvas.rect_filled(0, 0, 50, 30, if upload then 0xFF884422 else 0xFF228844)
    canvas.finish()
end

return { draw = function(ctx: UiContext)
    local upload = state.get("upload")
    local mark_before_combo = state.get("mark_before_combo")
    if mark_before_combo then
        draw_mark(upload)
        ui.same_line()
        ui.set_next_width(60)
    end
    local mode, changed = ui.combo("Mode", 1, {"One", "Two", "Three", "Four", "Five", "Six",
        "Seven", "Eight", "Nine", "Ten", "Eleven", "Twelve", "Thirteen", "Fourteen"})
    if changed then state.set("mode", mode) end
    if not mark_before_combo then draw_mark(upload) end
    if upload then
        local image = sources.tensor("image")
        if image then ui.image("Image", image, { width = 256, height = 256, min = 0, max = 1 }) end
    end
    state.set("frame", ctx.frame)
end }
)luau");
    sibling.set_piece("held_sibling", "held_sibling", R"luau(
return { draw = function(_ctx: UiContext)
    local w, h = ui.avail_size()
    if ui.button("Mode", w, h) then state.set("clicked", true) end
end }
)luau");
    REQUIRE_MESSAGE(opener.diagnostic().ok(), opener.diagnostic().message);
    REQUIRE_MESSAGE(sibling.diagnostic().ok(), sibling.diagnostic().message);

    constexpr ImU32 old_body = 0xFF228844u;
    constexpr ImU32 new_body = 0xFF884422u;
    constexpr float boundary = 110;
    caliper_ui::UiFrameInput input, sibling_input;
    const auto draw = [&](ImVec2 pointer, bool down, bool upload = true, bool clip_anchor = false) {
        surface.begin(pointer, down);
        sibling_input.frame = ++input.frame;
        CAPTURE(input.frame);
        if (clip_anchor)
            ImGui::PushClipRect({0, boundary}, ImGui::GetIO().DisplaySize, true);
        const auto first = opener.draw({12, 12}, {260, boundary}, input, {});
        if (clip_anchor)
            ImGui::PopClipRect();
        const auto second = sibling.draw({12, boundary}, {500, 280}, sibling_input, {});
        surface.end(upload);
        REQUIRE_MESSAGE(first.error.ok(), first.error.message);
        REQUIRE_MESSAGE(second.error.ok(), second.error.message);
        CHECK_FALSE(first.retried_after_gc);
        CHECK_FALSE(second.retried_after_gc);
        CHECK_FALSE(second.loading);
        CHECK(second.frames == input.frame);
        return std::array{first, second};
    };
    const auto initial = draw({3, 3}, false);
    REQUIRE_FALSE(initial[0].loading);
    REQUIRE(initial[0].widgets.size() == 2);
    REQUIRE(initial[1].widgets.size() == 1);
    const auto& combo = initial[0].widgets.front().rect;
    const ImVec2 at_combo(combo[0] + combo[2] / 4, combo[1] + combo[3] / 2);
    draw(at_combo, false);
    draw(at_combo, true);
    draw(at_combo, false);
    auto visible = draw(at_combo, false);
    REQUIRE_FALSE(visible[0].loading);
    REQUIRE(visible[0].frames == input.frame);
    REQUIRE(drew_color(old_body));

    const ImRect clip = popup_clip();
    const auto& rect = initial[1].widgets.front().rect;
    const ImRect button({rect[0], rect[1]}, {rect[0] + rect[2], rect[1] + rect[3]});
    ImRect overlap = clip;
    overlap.ClipWith(button);
    REQUIRE(overlap.GetWidth() > 0.0f);
    REQUIRE(overlap.GetHeight() > 0.0f);
    const ImVec2 at_popup = overlap.GetCenter();
    const ImVec2 outside{(clip.Max.x + button.Max.x) / 2, at_popup.y};
    REQUIRE(button.Contains(outside));
    REQUIRE_FALSE(clip.Contains(outside));

    using Input = caliper_ui::UiPieceInput;
    ImGuiContext& destination = *ImGui::GetCurrentContext();
    const auto* popup_owner = Input::popup_owner(destination);
    REQUIRE(popup_owner != nullptr);
    ImGuiContext* piece = nullptr;
    {
        caliper_ui::UiPieceContextScope current(opener);
        piece = ImGui::GetCurrentContext();
    }

    std::uint64_t upload_frame = 0;
    const ImTextureData* image = nullptr;
    int private_frame = 0;
    const auto request_upload = [&] {
        upload_frame = input.frame + 1;
        input.states["upload"] = true;
        input.source_revision = 1;
        input.bound_sources = {{"slot", "image", caliper::SourceState::ready, 1}};
        input.tensors["image"] = {{256, 256}, "f64", std::vector<double>(256 * 256, 0.5)};
        const auto pending = draw(at_popup, false, false);
        private_frame = piece->FrameCount;
        for (const auto* texture : ImGui::GetPlatformIO().Textures)
            if (texture->Width == 256 && texture->Height == 256 && texture->Status == ImTextureStatus_WantCreate)
                image = texture;
        REQUIRE(image != nullptr);
        return pending;
    };
    const auto start_upload = [&] {
        const auto pending = request_upload();
        REQUIRE(piece->OpenPopupStack.Size == 1);
        const ImGuiWindow* popup = piece->OpenPopupStack.back().Window;
        REQUIRE(popup != nullptr);
        REQUIRE(popup->Active);
        REQUIRE_FALSE(popup->Hidden);
        return pending;
    };
    const auto check_held = [&](const caliper_ui::UiPanelDrawOutput& frame) {
        REQUIRE(frame.loading);
        REQUIRE(frame.kept_last_good_frame);
        CHECK(frame.source_gate.step == 1);
        CHECK(frame.shown_step == visible[0].shown_step);
        CHECK(frame.frames == visible[0].frames);
        CHECK(frame.state_writes.empty());
        CHECK(piece->FrameCount == private_frame);
        CHECK(drew_color(old_body));
    };
    const auto check_dismissed = [&] {
        CHECK(popup_clip().GetHeight() <= 0.0f);
        CHECK(Input::popup_owner(destination) == nullptr);
    };

    SUBCASE("outside dismissal") {
        const auto pending = start_upload();
        check_held(pending[0]);
        REQUIRE(Input::popup_owns_pointer(destination));
        const auto before_dismissal = draw(outside, false, false);
        check_held(before_dismissal[0]);
        REQUIRE(popup_clip().Contains(at_popup));
        REQUIRE(Input::popup_owner(destination) == popup_owner);

        const auto dismissed = draw(outside, true, false);
        check_held(dismissed[0]);
        check_dismissed();
        CHECK(Input::pointer_owner(destination) == popup_owner);
        CHECK_FALSE(wrote(dismissed[1], "clicked"));

        const auto released = draw(outside, false, false);
        check_held(released[0]);
        check_dismissed();
        CHECK(Input::pointer_owner(destination) == popup_owner);
        CHECK_FALSE(wrote(released[1], "clicked"));

        // The next click lands where the popup previously covered the sibling.
        const auto hovered = draw(at_popup, false, false);
        check_held(hovered[0]);
        const auto* sibling_owner = Input::pointer_owner(destination);
        REQUIRE(sibling_owner != nullptr);
        REQUIRE(sibling_owner != popup_owner);
        CHECK_FALSE(Input::popup_owns_pointer(destination));
        CHECK_FALSE(wrote(hovered[1], "clicked"));

        const auto fresh_press = draw(at_popup, true, false);
        check_held(fresh_press[0]);
        CHECK(Input::pointer_owner(destination) == sibling_owner);
        CHECK_FALSE(wrote(fresh_press[1], "clicked"));
        const auto fresh_release = draw(at_popup, false, false);
        check_held(fresh_release[0]);
        CHECK(wrote(fresh_release[1], "clicked"));
        REQUIRE(image->Status == ImTextureStatus_WantCreate);

        const auto ack = draw(at_popup, false);
        check_held(ack[0]);
        CHECK_FALSE(wrote(ack[1], "clicked"));
        REQUIRE(image->Status == ImTextureStatus_OK);
        const auto promoted = draw(at_popup, false);
        REQUIRE_FALSE(promoted[0].loading);
        CHECK(promoted[0].frames == visible[0].frames + 1);
        CHECK(promoted[0].shown_step == 1);
        CHECK(piece->FrameCount == private_frame);
        REQUIRE(promoted[0].state_writes.size() == 1);
        CHECK(promoted[0].state_writes.front().id == "frame");
        CHECK(promoted[0].state_writes.front().value == upload_frame);
        CHECK(drew_color(new_body));
        CHECK_FALSE(drew_color(old_body));
        check_dismissed();
        CHECK(Input::pointer_owner(destination) == sibling_owner);
        CHECK_FALSE(wrote(promoted[1], "clicked"));
    }

    SUBCASE("Escape dismissal") {
        destination.IO.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        check_held(start_upload()[0]);
        REQUIRE(popup_clip().Contains(at_popup));
        REQUIRE(Input::popup_owner(destination) == popup_owner);
        REQUIRE(Input::popup_owns_pointer(destination));

        const auto& opened = piece->OpenPopupStack.back();
        const auto* restore_window = opened.RestoreNavWindow;
        REQUIRE(restore_window != nullptr);
        REQUIRE(restore_window == opened.Window->ParentWindow);
        REQUIRE(restore_window->WasActive);
        REQUIRE(piece->NavWindow == opened.Window);
        REQUIRE(piece->NavLayer == ImGuiNavLayer_Main);
        REQUIRE(piece->ActiveId == 0);
        REQUIRE((opened.Window->Flags & ImGuiWindowFlags_Modal) == 0);
        REQUIRE((piece->IO.ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard) != 0);
        {
            caliper_ui::UiPieceContextScope current(opener);
            REQUIRE(ImGui::TestKeyOwner(ImGuiKey_Escape, ImGuiKeyOwner_NoOwner));
        }

        const auto check_closed = [&] {
            check_dismissed();
            CHECK_FALSE(Input::popup_owns_pointer(destination));
            CHECK(piece->OpenPopupStack.empty());
            CHECK(piece->NavWindow == restore_window);
        };

        destination.IO.AddKeyEvent(ImGuiKey_Escape, true);
        const auto dismissed = draw(at_popup, false, false);
        REQUIRE(std::any_of(destination.InputEventsTrail.begin(), destination.InputEventsTrail.end(),
            [](const ImGuiInputEvent& event) {
                return event.Type == ImGuiInputEventType_Key && event.Key.Key == ImGuiKey_Escape && event.Key.Down;
            }));
        check_held(dismissed[0]);
        REQUIRE(image->Status == ImTextureStatus_WantCreate);
        check_closed();
        CHECK_FALSE(wrote(dismissed[1], "clicked"));

        destination.IO.AddKeyEvent(ImGuiKey_Escape, false);
        const auto ack = draw(at_popup, false);
        check_held(ack[0]);
        CHECK_FALSE(ImGui::GetKeyData(&destination, ImGuiKey_Escape)->Down);
        REQUIRE(image->Status == ImTextureStatus_OK);

        const auto promoted = draw(at_popup, false);
        REQUIRE_FALSE(promoted[0].loading);
        CHECK(promoted[0].frames == visible[0].frames + 1);
        CHECK(promoted[0].shown_step == 1);
        CHECK(piece->FrameCount == private_frame);
        REQUIRE(promoted[0].state_writes.size() == 1);
        CHECK(promoted[0].state_writes.front().id == "frame");
        CHECK(promoted[0].state_writes.front().value == upload_frame);
        CHECK(drew_color(new_body));
        CHECK_FALSE(drew_color(old_body));
        check_closed();
    }

    SUBCASE("dismissal when the anchor clips before promotion") {
        const auto pending = start_upload();
        REQUIRE(pending[0].loading);
        REQUIRE(popup_clip().Contains(at_popup));
        REQUIRE(drew_color(old_body));

        const auto clipped = draw(at_popup, false, false, true);
        REQUIRE(clipped[0].loading);
        REQUIRE_FALSE(drew_color(old_body));
        REQUIRE(popup_clip().GetHeight() <= 0.0f);
        REQUIRE(image->Status == ImTextureStatus_WantCreate);

        const auto ack = draw(at_popup, false);
        REQUIRE(ack[0].loading);
        REQUIRE(drew_color(old_body));
        REQUIRE(image->Status == ImTextureStatus_OK);

        const auto promoted = draw(at_popup, false);
        REQUIRE_FALSE(promoted[0].loading);
        REQUIRE(drew_color(new_body));
        REQUIRE(promoted[0].state_writes.size() == 1);
        REQUIRE(promoted[0].state_writes.front().id == "frame");
        REQUIRE(promoted[0].state_writes.front().value == upload_frame);
        CHECK(popup_clip().GetHeight() <= 0.0f);
    }

    const auto popup_left = [] {
        float left = std::numeric_limits<float>::infinity();
        for (const auto* list : ImGui::GetDrawData()->CmdLists) {
            if (!list->_OwnerName || std::string_view(list->_OwnerName).compare(0, 8, "##Combo_") != 0)
                continue;
            for (const auto& vertex : list->VtxBuffer)
                left = std::min(left, vertex.pos.x);
        }
        return left;
    };
    const auto check_promotion = [&](const caliper_ui::UiPanelDrawOutput& frame) {
        REQUIRE_FALSE(frame.loading);
        CHECK(frame.frames == visible[0].frames + 1);
        CHECK(frame.shown_step == 1);
        CHECK(piece->FrameCount == private_frame);
        REQUIRE(frame.state_writes.size() == 1);
        CHECK(frame.state_writes.front().id == "frame");
        CHECK(frame.state_writes.front().value == upload_frame);
        CHECK(drew_color(new_body));
        CHECK_FALSE(drew_color(old_body));
    };

    SUBCASE("the surface clips the held popup while the body stays visible") {
        // Keep the body mark to the left of the ordinary combo for this resize.
        input.states["mark_before_combo"] = true;
        visible = draw(at_popup, false);
        REQUIRE_FALSE(visible[0].loading);
        REQUIRE(visible[0].widgets.size() == 2);
        REQUIRE(visible[0].widgets.front().kind == "canvas");
        REQUIRE(drew_color(old_body));
        REQUIRE(piece->OpenPopupStack.Size == 1);
        const ImGuiWindow* popup = piece->OpenPopupStack.back().Window;
        REQUIRE(popup != nullptr);
        const ImRect recorded_popup = popup->OuterRectClipped;

        check_held(start_upload()[0]);
        REQUIRE(popup->OuterRectClipped.GetWidth() > 0.0f);
        REQUIRE(recorded_popup.GetWidth() > 0.0f);
        REQUIRE(popup_clip().GetWidth() > 0.0f);
        const float vertex_left = popup_left();
        REQUIRE(std::isfinite(vertex_left));
        REQUIRE(Input::popup_owner(destination) == popup_owner);

        const ImVec2 full_size = destination.IO.DisplaySize;
        const ImVec2 origin = ImGui::GetMainViewport()->Pos;
        const float right = std::floor(std::min({recorded_popup.Min.x, popup->OuterRectClipped.Min.x, vertex_left}));
        const ImRect resized(origin, {right, origin.y + full_size.y});
        const auto& mark = visible[0].widgets.front().rect;
        REQUIRE(resized.Contains(ImRect({mark[0], mark[1]}, {mark[0] + mark[2], mark[1] + mark[3]})));
        ImRect visible_button = button;
        visible_button.ClipWith(resized);
        REQUIRE(visible_button.GetWidth() > 0.0f);
        REQUIRE(visible_button.GetHeight() > 0.0f);
        const ImVec2 at_sibling = visible_button.GetCenter();
        CAPTURE(right);
        destination.IO.DisplaySize.x = resized.GetWidth();
        const auto clipped = draw(at_sibling, false, false);
        REQUIRE(ImGui::GetMainViewport()->Pos.x + ImGui::GetMainViewport()->Size.x == right);
        check_held(clipped[0]);
        CHECK(popup_left() >= right);
        CHECK(Input::popup_owner(destination) == nullptr);
        CHECK_FALSE(Input::popup_owns_pointer(destination));

        const auto press = draw(at_sibling, true, false);
        check_held(press[0]);
        const auto* press_owner = Input::pointer_owner(destination);
        CHECK(press_owner != nullptr);
        CHECK(press_owner != popup_owner);
        CHECK_FALSE(Input::popup_owns_pointer(destination));
        CHECK_FALSE(wrote(press[1], "clicked"));
        const auto release = draw(at_sibling, false, false);
        check_held(release[0]);
        CHECK(Input::pointer_owner(destination) == press_owner);
        CHECK(wrote(release[1], "clicked"));
        REQUIRE(image->Status == ImTextureStatus_WantCreate);

        const auto ack = draw(at_sibling, false);
        check_held(ack[0]);
        REQUIRE(image->Status == ImTextureStatus_OK);
        destination.IO.DisplaySize = full_size;
        const auto promoted = draw(at_popup, false);
        check_promotion(promoted[0]);
        check_dismissed();
        CHECK_FALSE(std::isfinite(popup_left()));
        CHECK_FALSE(Input::popup_owns_pointer(destination));
    }

    SUBCASE("Escape closes the combo on the draw that requests the upload") {
        destination.IO.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        REQUIRE(piece->OpenPopupStack.Size == 1);
        const auto& opened = piece->OpenPopupStack.back();
        const auto* restore_window = opened.RestoreNavWindow;
        REQUIRE(opened.Window != nullptr);
        REQUIRE(restore_window != nullptr);
        REQUIRE(restore_window == opened.Window->ParentWindow);
        REQUIRE(restore_window->Active);
        REQUIRE(piece->NavWindow == opened.Window);
        REQUIRE(piece->NavLayer == ImGuiNavLayer_Main);
        REQUIRE(piece->ActiveId == 0);
        REQUIRE((opened.Window->Flags & ImGuiWindowFlags_Modal) == 0);
        const int before_upload = piece->FrameCount;

        const auto check_closed = [&] {
            check_dismissed();
            CHECK_FALSE(std::isfinite(popup_left()));
            CHECK_FALSE(Input::popup_owns_pointer(destination));
            CHECK(piece->OpenPopupStack.empty());
            CHECK(piece->NavWindow == restore_window);
        };

        destination.IO.AddKeyEvent(ImGuiKey_Escape, true);
        const auto pending = request_upload();
        REQUIRE(private_frame == before_upload + 1);
        REQUIRE(std::any_of(piece->InputEventsTrail.begin(), piece->InputEventsTrail.end(),
            [](const ImGuiInputEvent& event) {
                return event.Type == ImGuiInputEventType_Key && event.Key.Key == ImGuiKey_Escape && event.Key.Down;
            }));
        REQUIRE(piece->OpenPopupStack.empty());
        REQUIRE(image->Status == ImTextureStatus_WantCreate);
        check_held(pending[0]);
        check_closed();

        destination.IO.AddKeyEvent(ImGuiKey_Escape, false);
        const auto ack = draw(at_popup, false);
        check_held(ack[0]);
        check_closed();
        REQUIRE(image->Status == ImTextureStatus_OK);

        const auto promoted = draw(at_popup, false);
        check_promotion(promoted[0]);
        check_closed();
    }
}

TEST_CASE("ui_piece: a held upload keeps committed text for the next script frame") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host;
    host.set_piece("held_editor", "held_editor", R"luau(
return { draw = function(_ctx: UiContext)
    local value = state.get("name")
    local text, changed = ui.input_text("Name", if type(value) == "string" then value else "")
    if changed then state.set("name", text) end
    if state.get("upload") then
        local image = sources.tensor("image")
        if image then ui.image("Image", image, { width = 256, height = 128, min = 0, max = 1 }) end
    end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);

    caliper_ui::UiFrameInput input;
    ImVec2 pointer{3, 3};
    ImVec2 displacement{0, 0};
    const auto draw = [&](bool down = false, bool upload = true, unsigned int character = 0) {
        if (character)
            ImGui::GetIO().AddInputCharacter(character);
        surface.begin(pointer, down);
        if (character) {
            const auto& characters = ImGui::GetIO().InputQueueCharacters;
            CHECK((characters.Size == 1 && characters.front() == character));
        }
        ++input.frame;
        CAPTURE(input.frame);
        const auto out = host.draw({12 + displacement.x, 12 + displacement.y},
                                   {480 + displacement.x, 300 + displacement.y}, input, {});
        CAPTURE(out.partial_frame);
        CAPTURE(out.source_gate.missing);
        surface.end(upload);
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        CHECK_FALSE(out.retried_after_gc);
        return out;
    };

    const auto initial = draw();
    REQUIRE_FALSE(initial.loading);
    REQUIRE(initial.widgets.size() == 1);
    const auto& field = initial.widgets.front().rect;
    pointer = {field[0] + field[2] / 4, field[1] + field[3] / 2};
    draw();
    draw(true);
    const auto typed = draw(false, true, 0x00e9);
    REQUIRE_FALSE(typed.loading);
    REQUIRE(typed.frames == input.frame);
    REQUIRE(typed.state_writes.size() == 1);
    CHECK(typed.state_writes.front().id == "name");
    REQUIRE(typed.state_writes.front().value == u8"\u00e9");
    input.states["name"] = typed.state_writes.front().value;

    ImGuiContext* piece = nullptr;
    {
        caliper_ui::UiPieceContextScope current(host);
        piece = ImGui::GetCurrentContext();
    }
    const ImGuiID editor = piece->InputTextState.ID;
    REQUIRE(editor != 0);
    const auto check_focus = [&] {
        CHECK(piece->ActiveId == editor);
        CHECK(ImGui::GetIO().WantTextInput);
        CHECK(caliper_ui::UiPieceInput::keyboard_captured(*ImGui::GetCurrentContext()));
    };
    check_focus();
    REQUIRE_FALSE(surface.ime_requests.empty());
    CHECK(surface.ime_requests.back().WantTextInput);

    input.states["upload"] = true;
    input.source_revision = 1;
    input.bound_sources = {{"slot", "image", caliper::SourceState::ready, 1}};
    input.tensors["image"] = {{256, 256}, "f64", std::vector<double>(256 * 256, 0.5)};
    const auto pending = draw(false, false);
    REQUIRE(pending.loading);
    REQUIRE(pending.kept_last_good_frame);
    CHECK(pending.frames == typed.frames);
    CHECK(pending.state_writes.empty());
    check_focus();
    const int private_frame = piece->FrameCount;

    bool move_editor = false;
    SUBCASE("keeps committed text in its display frame") {}
    SUBCASE("moves the reported caret with held and promoted output") { move_editor = true; }
    const auto original_caret = surface.ime_requests.back().InputPos;
    const auto check_caret = [&] {
        const auto& ime = surface.ime_requests.back();
        CHECK(ime.WantTextInput);
        CHECK(ime.WantVisible);
        CHECK(ime.InputPos.x == original_caret.x + displacement.x);
        CHECK(ime.InputPos.y == original_caret.y + displacement.y);
    };
    if (move_editor) {
        REQUIRE(surface.ime_requests.back().WantVisible);
        displacement = {24, 12};
    }

    // The destination acknowledges the image only after this held frame ends.
    const auto held = draw(false, true, 0x00f1);
    REQUIRE(held.loading);
    REQUIRE(held.kept_last_good_frame);
    CHECK(held.source_gate.complete());
    CHECK(held.source_gate.step == 1);
    CHECK(held.frames == typed.frames);
    CHECK(held.state_writes.empty());
    CHECK(piece->FrameCount == private_frame);
    check_focus();
    if (move_editor) {
        check_caret();
        displacement = {32, 16};
    }

    const auto promoted = draw();
    REQUIRE_FALSE(promoted.loading);
    CHECK(promoted.shown_step == 1);
    CHECK(promoted.frames == typed.frames + 1);
    CHECK(promoted.state_writes.empty());
    CHECK(piece->FrameCount == private_frame);
    check_focus();
    if (move_editor) check_caret();

    const auto next = draw();
    REQUIRE_FALSE(next.loading);
    CHECK(next.frames == promoted.frames + 1);
    CHECK(piece->FrameCount == private_frame + 1);
    check_focus();
    REQUIRE(next.state_writes.size() == 1);
    CHECK(next.state_writes.front().id == "name");
    CHECK(next.state_writes.front().value == u8"\u00e9\u00f1");
}

TEST_CASE("ui_piece: a press continues through a held upload") {
    PanelSurface surface;
    caliper_ui::UiPanelHost host, sibling;
    host.set_piece("held_actions", "held_actions", R"luau(
return { draw = function(_ctx: UiContext)
    if ui.button("Action", 120, 36) then state.set("clicked", true) end
    if state.get("upload") then
        local image = sources.tensor("image")
        if image then ui.image("Image", image, { width = 128, height = 128, min = 0, max = 1 }) end
    end
end }
)luau");
    sibling.set_piece("held_neighbor", "held_neighbor", R"luau(
return { draw = function(_ctx: UiContext)
    if ui.button("Sibling", 110, 50) then state.set("clicked", true) end
end }
)luau");
    REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
    REQUIRE_MESSAGE(sibling.diagnostic().ok(), sibling.diagnostic().message);

    caliper_ui::UiFrameInput input;
    ImVec2 pointer{3, 3};
    bool sibling_clicked = false;
    const auto draw = [&](bool down = false, bool acknowledge = false) {
        surface.begin(pointer, down);
        ++input.frame;
        caliper_ui::UiFrameInput sibling_input;
        sibling_input.frame = input.frame;
        // The sibling can collect this frame's input before the upload path runs.
        const auto next = sibling.draw({350, 70}, {480, 150}, sibling_input, {});
        sibling_clicked |= wrote(next, "clicked");
        const auto out = host.draw({12, 12}, {320, 300}, input, {});
        surface.end(acknowledge);
        REQUIRE_MESSAGE(next.error.ok(), next.error.message);
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        return out;
    };
    const auto initial = draw(false, true);
    REQUIRE_FALSE(initial.widgets.empty());
    const auto& rect = initial.widgets.front().rect;
    const ImVec2 button{rect[0] + rect[2] / 2, rect[1] + rect[3] / 2};
    pointer = button;
    draw(false, true);
    ImGuiContext* piece = nullptr;
    {
        const caliper_ui::UiPieceContextScope scope(host);
        piece = ImGui::GetCurrentContext();
    }
    const auto check_held = [](const caliper_ui::UiPanelDrawOutput& out) {
        REQUIRE(out.loading);
        REQUIRE(out.kept_last_good_frame);
        CHECK(out.state_writes.empty());
    };
    const auto start_upload = [&](bool down) {
        input.states["upload"] = true;
        input.source_revision = 1;
        input.bound_sources = {{"slot", "image", caliper::SourceState::ready, 1}};
        input.tensors["image"] = {{256, 256}, "f64", std::vector<double>(256 * 256, 0.5)};
        check_held(draw(down));
        const auto& textures = ImGui::GetPlatformIO().Textures;
        REQUIRE(std::any_of(textures.begin(), textures.end(), [](const ImTextureData* texture) {
            return texture->Width == 256 && texture->Height == 256 && texture->Status == ImTextureStatus_WantCreate;
        }));
    };
    const auto check_promoted = [&](bool down) {
        const auto promoted = draw(down, true);
        REQUIRE_FALSE(promoted.loading);
        REQUIRE(promoted.shown_step == 1);
        CHECK(promoted.state_writes.empty());
    };

    SUBCASE("the press starts before the wait") {
        REQUIRE_FALSE(draw(true, true).loading);
        const ImGuiID pressed = piece->ActiveId;
        REQUIRE_NE(pressed, 0);
        auto& destination = *ImGui::GetCurrentContext();
        const auto* owner = caliper_ui::UiPieceInput::pointer_owner(destination);
        REQUIRE(owner != nullptr);
        start_upload(true);
        // The pointer crosses another panel and returns. The panel that has the press keeps it.
        pointer = {405, 95};
        check_held(draw(true));
        CHECK(piece->ActiveId == pressed);
        CHECK(caliper_ui::UiPieceInput::pointer_owner(destination) == owner);
        pointer = button;
        check_held(draw(true, true));
        check_promoted(true);
        CHECK(piece->ActiveId == pressed);

        SUBCASE("and the release after it is a click") {
            CHECK_FALSE(wrote(draw(true, true), "clicked"));
            CHECK(wrote(draw(false, true), "clicked"));
        }
        SUBCASE("and another application takes it with the focus") {
            ImGui::GetIO().AddFocusEvent(false);
            CHECK_FALSE(wrote(draw(true, true), "clicked"));
            CHECK(piece->ActiveId == 0);
            CHECK_FALSE(wrote(draw(false, true), "clicked"));
        }
        CHECK_FALSE(sibling_clicked);
    }
    SUBCASE("the click starts and ends in the wait") {
        start_upload(false);
        const int frame = piece->FrameCount;
        check_held(draw(true));
        check_held(draw(false, true));
        check_promoted(false);
        CHECK(piece->FrameCount == frame);
        // Each script frame takes the input of one display frame.
        CHECK_FALSE(wrote(draw(false, true), "clicked"));
        CHECK(wrote(draw(false, true), "clicked"));
    }
}

TEST_CASE("ui_piece: the published pen takes both buttons before a private frame can run") {
    using caliper_ui::UiPieceInput;
    PieceDisplay context;
    auto& host = *context.imgui;
    host.IO.ConfigInputTrickleEventQueue = false;
    UiPieceInput pad;
    const auto draw = [&](bool reserve = false) {
        context.new_frame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({400, 300});
        ImGui::Begin("Pad", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        ImGui::SetCursorScreenPos({20, 20});
        ImGui::BeginChild("Body", {200, 200});
        pad.observe(host, *ImGui::GetCurrentWindow(), {20, 20});
        if (reserve) UiPieceInput::reserve_escape(host);
        pad.collect_live(host, false);
        pad.accept_hits({}, caliper_ui::UiPiecePopup::None);
        pad.accept_pen({{10, 10}, {110, 110}});
        ImGui::EndChild();
        ImGui::End();
        context.end_frame();
    };
    draw();
    auto button = ImGuiMouseButton_Left;
    bool cancel = false, reserve = false;
    SUBCASE("Left endpoint") {}
    SUBCASE("Right endpoint") { button = ImGuiMouseButton_Right; }
    SUBCASE("Right press and Escape in one display") { button = ImGuiMouseButton_Right; cancel = true; }
    SUBCASE("A higher priority command owns Escape") { cancel = reserve = true; }
    host.IO.AddMousePosEvent(60, 60);
    host.IO.AddMouseButtonEvent(button, true);
    if (cancel) host.IO.AddKeyEvent(ImGuiKey_Escape, true);
    draw(reserve);
    CHECK(UiPieceInput::keyboard_owner(host) == &pad);
    CHECK(UiPieceInput::pen_cancelled(host) == (cancel && !reserve));
    host.IO.AddMousePosEvent(350, 240);
    host.IO.AddMouseButtonEvent(button, false);
    if (cancel) host.IO.AddKeyEvent(ImGuiKey_Escape, false);
    draw();
    CHECK_FALSE(UiPieceInput::pen_cancelled(host));
    std::unique_ptr<ImGuiContext, decltype(&ImGui::DestroyContext)> piece(
        ImGui::CreateContext(), ImGui::DestroyContext);
    ImGui::SetCurrentContext(&host);
    int press = 0, escape = 0, release = 0, batch = 0;
    ImVec2 point;
    while (pad.pending_action()) {
        ++batch;
        pad.begin(host, *piece);
        REQUIRE_FALSE(piece->InputEventsQueue.empty());
        for (const auto& event : piece->InputEventsQueue) {
            if (event.Type == ImGuiInputEventType_MousePos) point = {event.MousePos.PosX, event.MousePos.PosY};
            if (event.Type == ImGuiInputEventType_MouseButton) {
                CHECK(event.MouseButton.Button == button);
                if (event.MouseButton.Down) {
                    press = batch;
                    CHECK(point.x == 60);
                } else {
                    release = batch;
                    if (!cancel) CHECK(point.x == 350);
                }
            }
            if (event.Type == ImGuiInputEventType_Key && event.Key.Key == ImGuiKey_Escape && event.Key.Down)
                escape = batch;
        }
        piece->IO.ClearEventsQueue();
    }
    CHECK(press > 0);
    CHECK(release > press);
    if (cancel && !reserve) CHECK(escape > press);
    else CHECK(escape == 0);
    host.IO.AddKeyEvent(ImGuiKey_Escape, true);
    draw();
    CHECK_FALSE(UiPieceInput::pen_cancelled(host));
}
