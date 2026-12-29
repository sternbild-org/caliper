// The pad piece of the Stroke Evidence instrument in its live panel: the first ink, and a press on a control by its name.
#include "runtime/blueprint_runtime/stroke_evidence.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_live.h"
#include "runtime/ui/control_press.h"

#include "runtime/blueprint_runtime/tests/exemplar_test_support.h"
#include "runtime/blueprint_runtime/tests/stroke_test_pen.h"
#include "runtime/blueprint_runtime/tests/stroke_test_surface.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {
using namespace caliper_host::stroke;
using namespace caliper_ui;
using namespace stroke_test;
namespace cb = caliper_builder;
using nlohmann::json;

// The real pad piece in its live panel.
struct DrawnPad : Pen {
    Surface surface;
    UiPanelHost pad{UiPanelHost::Mode::Live};
    UiPanelDrawOutput out;
    std::string press;      // the control to press by its name
    bool pressed = false;   // the app acknowledged the press in this frame
    bool can_evaluate = true;

    DrawnPad() : Pen(true) {
        ImGui::GetIO().DisplaySize = {520, 700};
        pad.set_piece(group.pad, group.pad, exemplar_test::read_text_file(
            CALIPER_EXAMPLES_DIR "/mnist/pieces/digit_draw_pad/10/ui.luau"));
        show();
    }

    void draw() {
        ControlPress request;
        if (!press.empty()) request.offer("ui:" + group.pad + ":" + press);
        begin();
        Controller::Placements places;
        auto& place = places[group.pad];
        place.current = control->current;
        auto now = input(group.pad);
        now.frame = ImGui::GetFrameCount();
        now.can_evaluate = can_evaluate;
        place.intake = [&](const auto& frame, auto& result) { return control->intake(frame, result, -1); };
        out = UiLivePanel::draw_linked(pad, {12, 12}, {492, 632}, now, {}, place);
        control->accept_input(false);
        control->stage(places);
        place.commit(out, now);
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        pressed = request.finish();
    }
    void show() { surface.until([&] { draw(); return out.published; }); }
};

// A new glyph holds a frame until its upload. The first ink brings no text that the empty pad did not prepare.
TEST_CASE("Digit Canvas shows the first ink in the frame that accepts it") {
    DrawnPad p;
    const auto canvas = std::find_if(p.out.widgets.begin(), p.out.widgets.end(),
                                     [](const auto& widget) { return widget.label == "digit_pad"; });
    REQUIRE(canvas != p.out.widgets.end());
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(canvas->rect[0] + canvas->rect[2] / 2, canvas->rect[1] + canvas->rect[3] / 2);
    p.show();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    p.surface.until([&] { p.draw(); return p.control->revision() == 1; });
    CHECK(p.out.published);
}

// Clear, Center and a stamp discard the picture of their own draw. The press is complete with its edit.
TEST_CASE("Digit Canvas acknowledges a named press in the frame that takes its edit") {
    DrawnPad p;
    p.edit('a', .5f);
    p.control->accept_input(false);
    p.show();
    auto edits = p.control->revision();
    for (const auto* name : {"Center", "7", "Clear"}) {
        CAPTURE(name);
        p.press = name;
        p.surface.until([&] {
            p.draw();
            REQUIRE(p.pressed == (p.control->revision() != edits));
            return p.pressed;
        });
        CHECK(p.control->revision() == ++edits);
        p.press.clear();
        p.show();
        CHECK(p.control->revision() == edits);
    }
    CHECK(p.control->pixels() == std::vector<float>(784));
}

// The worker of the pad tells the press which controls its frames have.
TEST_CASE("A press on a control that the Digit Canvas does not offer ends") {
    DrawnPad p;
    ControlPress request;
    std::string control = "ui:" + p.group.pad + ":", why;
    SUBCASE("The pad has no such control") {
        control += "Undo";
        why = "the blueprint page has no such control, and the app has no open work. It has ";
        for (const auto* name : {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "Center", "Clear"})
            why += (*name == '0' ? "ui:" : ", ui:") + p.group.pad + ":" + name;
    }
    SUBCASE("The pad cannot use the model") {
        p.can_evaluate = false;
        control += "Clear";
        why = "the control is disabled, and the app has no open work";
    }
    const auto draw = [&](const std::vector<OpenWork>& work) {
        request.offer(control);
        p.draw();
        return request.answer("blueprint", work);
    };
    for (int frames = 0; frames < 3; ++frames)
        p.surface.until([&] {
            CHECK(draw({{"a command job"}}).error.empty());
            return p.out.published;
        });
    ControlPress::Answer last;
    p.surface.until([&] { last = draw({}); return !last.error.empty(); });
    CHECK(last.error == "press " + control + ": " + why);
}

}  // namespace
