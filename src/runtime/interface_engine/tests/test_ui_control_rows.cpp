// The pieces of the demo, drawn at their panel sizes in an app window of 800 by 600 points, and three of them also in Build
// at 1440 by 900 points. Each control must end inside its panel, a press on it must work, and no text may cover another one.
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_look.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"

#include "../../../../tests/support/demo_piece.h"
#include "../../../../tests/support/headless_page_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// The look gives the plates of the segments two colors that nothing else has.
constexpr ImU32 plate = IM_COL32(17, 61, 113, 255);
constexpr ImU32 selected_plate = IM_COL32(67, 29, 113, 255);

void check_inside(const ImRect& item, const ImRect& bounds) {
    CHECK(item.GetWidth() > 0.0f);
    CHECK(item.Min.x >= bounds.Min.x);
    CHECK(item.Max.x <= bounds.Max.x);
    CHECK(item.Min.y >= bounds.Min.y);
    CHECK(item.Max.y <= bounds.Max.y);
}

struct Panel {
    caliper_test::HeadlessPageUi ui;
    caliper_ui::UiLookColors look = caliper_ui::sternbild_ui_look();
    caliper_ui::UiPanelHost host;
    caliper_ui::UiFrameInput input;
    ImRect body;
    caliper_ui::UiPanelDrawOutput out;

    Panel(const char* piece, float width, float height) : body(24.0f, 24.0f, 24.0f + width, 24.0f + height) {
        std::ifstream file(caliper_test::demo_piece(piece), std::ios::binary);
        host.set_piece(piece, piece, std::string(std::istreambuf_iterator<char>(file), {}));
        REQUIRE_MESSAGE(host.diagnostic().ok(), host.diagnostic().message);
        input.panel_id = piece;
        input.run = "mnist";
        input.cursor.live = true;
        input.app_evaluates = true;
        input.tensors["eval_result"] = {{0, 795}, "f32", {}};    // no result yet
        look.plate = look.plate_hover = plate;
        look.accent = selected_plate;
    }

    void draw() {
        ui.frame([&] {
            ImGui::SetNextWindowPos(body.Min);
            ImGui::SetNextWindowSize(body.GetSize());
            ImGui::Begin("##control_rows", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
            ++input.frame;
            out = host.draw(body.Min, body.Max, input, look);
            ImGui::End();
        });
        REQUIRE_MESSAGE(out.error.ok(), out.error.message);
        REQUIRE_MESSAGE(out.missing_sources.empty(), out.source_gate.missing);
        for (const auto& write : out.state_writes) input.states[write.id] = write.value;
    }

    ImRect control(std::string_view label) const {
        const auto found = std::find_if(out.widgets.begin(), out.widgets.end(),
                                        [&](const auto& widget) { return widget.label == label; });
        REQUIRE_MESSAGE(found != out.widgets.end(), label);
        const auto& [x, y, w, h] = found->rect;
        return ImRect(x, y, x + w, y + h);
    }

    // The items of each segmented control, in the order of the piece.
    std::vector<ImRect> segments() const {
        std::vector<ImRect> found;
        for (const ImDrawList* list : ImGui::GetDrawData()->CmdLists)
            for (const ImDrawCmd& command : list->CmdBuffer)
                for (unsigned i = 0; i + 5 < command.ElemCount; i += 6) {    // a filled rectangle has two triangles
                    const auto at = [&](unsigned k) {
                        return list->VtxBuffer[command.VtxOffset + list->IdxBuffer[command.IdxOffset + i + k]];
                    };
                    if (at(0).col != plate && at(0).col != selected_plate) continue;
                    if (at(0).uv.x != at(2).uv.x || at(0).col != at(5).col) continue;
                    found.emplace_back(at(0).pos, at(2).pos);
                    check_inside(found.back(), ImRect(command.ClipRect));
                }
        return found;
    }

    void check_controls() const {
        static const std::set<std::string, std::less<>> controls{"button", "small_button", "checkbox", "segmented"};
        for (const auto& widget : out.widgets)
            if (controls.count(widget.kind)) {
                CAPTURE(widget.label);
                check_inside(control(widget.label), body);
            }
    }

    // The words of the panel. The middle of a glyph must stand in no other one.
    std::string check_words() {
        caliper_ui::UiPieceContextScope piece(host);
        const auto glyphs = caliper_test::drawn_glyphs(body);
        for (std::size_t i = 0; i < glyphs.size(); ++i)
            for (std::size_t k = i + 1; k < glyphs.size(); ++k) {
                const auto &a = glyphs[i], &b = glyphs[k];
                if (!a.ink.Contains(b.ink.GetCenter()) && !b.ink.Contains(a.ink.GetCenter())) continue;
                FAIL_CHECK("'" << static_cast<char>(a.letter) << "' and '" << static_cast<char>(b.letter) << "' stand on ("
                               << a.ink.Min.x << ", " << a.ink.Min.y << ")");
            }
        return caliper_test::drawn_words(body);
    }

    void press(const ImRect& rect) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(rect.GetCenter().x, rect.GetCenter().y);
        draw();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        draw();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        draw();
    }

    // Press the last segment first, because a press on the selected one changes nothing.
    void check_segments(const std::vector<std::pair<const char*, nlohmann::json>>& results) {
        const auto items = segments();
        REQUIRE(items.size() == results.size());
        for (std::size_t i = items.size(); i-- > 0;) {
            CAPTURE(i);
            press(items[i]);
            CHECK(input.states[results[i].first] == results[i].second);
        }
    }
};

}  // namespace

TEST_CASE("Convolutional Layers keeps each of its three selectors in its panel") {
    Panel panel("conv_layer_maps", 352.0f, 229.0f);
    panel.draw();
    panel.check_controls();
    panel.check_segments({{"act_mode", "relu"}, {"act_mode", "signed"}, {"sort_mode", "index"}, {"sort_mode", "energy"},
                          {"colormap", "magma"}, {"colormap", "viridis"}, {"colormap", "inferno"}, {"colormap", "greys"}});
}

TEST_CASE("MaxPool and Channel Detail keeps its layer selector and its two buttons in its panel") {
    Panel panel("pool_and_channel_detail", 291.0f, 199.0f);
    panel.input.states["selected_channel"] = 2;
    panel.input.props = {{"stroke", {{"filter", false}}}};
    panel.draw();
    panel.check_controls();
    panel.check_segments({{"selected_layer", "conv1"}, {"selected_layer", "conv2"}, {"selected_layer", "pool1"}});
    panel.press(panel.control("-"));
    CHECK(panel.input.states["selected_channel"] == 1);
    panel.press(panel.control("+"));
    CHECK(panel.input.states["selected_channel"] == 2);
}

TEST_CASE("Digit Canvas keeps its tools and its two buttons in its panel") {
    Panel panel("digit_draw_pad", 168.0f, 465.0f);
    // The page sends each pen action in one command, and the app answers with the next revision.
    panel.input.viewer_only = true;
    panel.input.page_command = "stroke.edit";
    auto& pen = panel.input.props["stroke"];
    pen = {{"remote", true}, {"writable", true}, {"window", "test"}, {"epoch", 1}, {"revision", 0}, {"gesture", 0},
           {"square", 3}, {"serial", 0}, {"pixels", std::vector<float>(28 * 28)}, {"input", nlohmann::json::array()},
           {"strokes", nlohmann::json::array()}, {"rasters", nlohmann::json::array()}};
    const auto sent = [&](std::string_view name) {
        REQUIRE(panel.out.commands.size() == 1);
        const auto& edit = panel.out.commands.front().args;
        pen["revision"] = edit.at("revision");
        for (const auto& action : edit.at("input"))
            if (action.at("action").get<std::string>() == name) return action;
        return nlohmann::json();
    };
    panel.draw();
    panel.check_controls();
    const auto tools = panel.segments();
    REQUIRE(tools.size() == 2);
    for (const bool erase : {true, false}) {
        CAPTURE(erase);
        panel.press(tools[erase ? 1 : 0]);
        panel.press(panel.control("digit_pad"));
        CHECK(sent("ink").value("erase", !erase) == erase);
    }
    for (const auto& [label, action] : {std::pair{"Clear", "clear"}, std::pair{"Center", "center"}}) {
        CAPTURE(label);
        panel.press(panel.control(label));
        CHECK_FALSE(sent(action).is_null());
    }
}

TEST_CASE("Stroke Evidence shows the complete label of its size selector") {
    Panel panel("stroke_evidence", 230.0f, 229.0f);
    panel.input.states["square_size"] = 1;
    panel.draw();
    panel.check_controls();
    {
        caliper_ui::UiPieceContextScope piece(panel.host);
        CHECK(caliper_test::drawn_words(panel.body).find("Square") != std::string::npos);
    }
    panel.check_segments({{"square_size", 1}, {"square_size", 3}, {"square_size", 5}, {"square_size", 6}});
}

namespace {

// A blend of two digits with the stored scan of an earlier evaluation, which has one flip at 0.5.
void give_blend(Panel& panel) {
    panel.input.tensors["bank"] = {{280, 224}, "f32", std::vector<double>(80 * 28 * 28, 0.5)};
    panel.input.tensors["meta"] = {{80, 4}, "f32", std::vector<double>(80 * 4)};
    panel.input.states["flip_scan"] = nlohmann::json::array({
        panel.input.run, "100 1 32 72 linear", "0.5 4 9 0.51 3.2",
        "0 1 0 0 0 0 0 0 4 0 0 0 0 0", "1 0 1 0 0 0 0 0 0 0 0 0 0 4"});
    panel.input.states["morph_alpha"] = 0.4;
}

bool has(const std::string& words, std::string_view part) {
    return words.find(part) != std::string::npos;
}

}  // namespace

TEST_CASE("Decision Boundary keeps each step of its blend in its panel") {
    Panel panel("morph_boundary_stage", 517.0f, 465.0f);
    give_blend(panel);
    panel.draw();
    panel.check_controls();
    const std::pair<const char*, double> steps[] = {
        {"A 0.0", 0.0}, {"-0.01", 0.39}, {"-0.001", 0.399}, {"Jump Flip 0.5000", 0.5},
        {"+0.001", 0.401}, {"+0.01", 0.41}, {"B 1.0", 1.0}};
    for (const auto& [label, alpha] : steps) {
        CAPTURE(label);
        panel.input.states["morph_alpha"] = 0.4;
        panel.press(panel.control(label));
        CHECK(panel.input.states["morph_alpha"].get<double>() == doctest::Approx(alpha));
    }
    panel.press(panel.control("Play"));
    panel.draw();
    panel.press(panel.control("Pause"));
    panel.draw();
    panel.control("Play");
}

TEST_CASE("Decision Boundary shows the longest title that fits above each picture") {
    for (const bool build : {false, true}) {
        CAPTURE(build);
        Panel panel("morph_boundary_stage", build ? 602.0f : 517.0f, build ? 758.0f : 465.0f);
        give_blend(panel);
        panel.draw();
        panel.draw();    // The second frame shows the stored scan.
        const std::string words = panel.check_words();
        CAPTURE(words);
        CHECK(has(words, build ? "Adigit0(#0)" : "Adigit0"));
        CHECK(has(words, "x(0.4000)"));
        CHECK(has(words, "Blendedx(0.4000)") == build);
        CHECK(has(words, "Flip4->9"));
        CHECK(has(words, "DeltaB-A"));
        CHECK(has(words, "Bdigit0"));
        CHECK(has(words, "alpha=1.000"));    // The last picture is inside the panel.
        CHECK(has(words, "Probability") == build);
    }
}

TEST_CASE("Digit Probe leaves out the high number of a scale that is too narrow for both") {
    const std::pair<ImVec2, bool> layouts[] = {{{527, 465}, true}, {{589, 758}, true}, {{240, 465}, false}};
    for (const auto& [size, both] : layouts) {
        CAPTURE(size.x);
        Panel panel("mnist_transform_probe", size.x, size.y);
        for (int page = 0; page < 8; ++page)
            panel.input.tensors["images_" + std::to_string(page)] = {{64, 784}, "f32", std::vector<double>(64 * 784, 0.5)};
        panel.input.tensors["labels"] = {{512}, "f32", std::vector<double>(512)};
        panel.input.series["loss"] = {{39.0}, {0.1}};
        panel.input.can_evaluate = false;
        // A complete map of a 6 x 6 cover. A cell holds the top class and the bits of the probability.
        std::string row;
        for (int column = 0; column < 23; ++column) row += column % 2 ? "03f7d0000" : "032541fef";
        auto& map = panel.input.states["shown_map"] = nlohmann::json::array({panel.input.run, "1 0 0 6 6 40"});
        for (int line = 0; line < 23; ++line) map.push_back(row);
        panel.draw();
        const std::string words = panel.check_words();
        CAPTURE(words);
        CHECK(has(words, "1.2347285e-08"));
        CHECK(has(words, "0.98828125") == both);
    }
}

TEST_CASE("Test Digit Inspector shows the labels of its axes when the plot has room for them") {
    for (const bool build : {false, true}) {
        CAPTURE(build);
        Panel panel("mnist_digit_inspector", 272.0f, build ? 727.0f : 434.0f);
        std::vector<double> labels(512), logits(512 * 10, -2.0);
        for (int i = 0; i < 512; ++i) {
            labels[i] = i % 10;
            logits[i * 10 + i % 10] = 4.0;
        }
        panel.input.tensors["labels"] = panel.input.tensors["selected_labels"] = {{512}, "f32", labels};
        panel.input.tensors["logits"] = {{512, 10}, "f32", logits};
        panel.input.tensors["trajectory"] = {{12, 10}, "f32", std::vector<double>(120, 0.1)};
        panel.input.tensors["image_top"] = panel.input.tensors["image_bot"] = {{14, 28}, "f32", std::vector<double>(14 * 28, 0.5)};
        panel.input.series["accuracy"] = {{0, 100, 200, 400}, {0.4, 0.7, 0.8, 0.9}};
        panel.draw();
        const std::string words = panel.check_words();
        CAPTURE(words);
        CHECK(has(words, "Confusionstep"));
        CHECK(has(words, "Predicted(0..9)") == build);
        CHECK(has(words, "True(0top..9)") == build);
    }
}
