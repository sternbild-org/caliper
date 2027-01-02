// Demo pieces at their panel sizes. Each control must fit and respond to a press. Text must not overlap.
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_look.h"
#include "runtime/interface_engine/ui_panel_host.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"

#include "../../../../tests/support/headless_page_ui.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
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
        // Each piece folder holds one version, the one that the demo blueprints pin.
        const std::filesystem::directory_iterator versions(
            std::filesystem::path(CALIPER_TEST_SOURCE_ROOT) / "examples" / "mnist" / "pieces" / piece);
        REQUIRE(versions != std::filesystem::directory_iterator());
        std::ifstream file(versions->path() / "ui.luau", std::ios::binary);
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

    std::string draw_text() {
        draw();
        CHECK(out.overlapping_text.empty());
        // The overlap report does not include the labels that ImPlot draws.
        caliper_ui::UiPieceContextScope piece(host);
        return caliper_test::drawn_words(body);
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

TEST_CASE("Decision Boundary keeps each step of its blend in its panel") {
    Panel panel("morph_boundary_stage", 517.0f, 465.0f);
    panel.input.tensors["bank"] = {{280, 224}, "f32", std::vector<double>(80 * 28 * 28, 0.5)};
    panel.input.tensors["meta"] = {{80, 4}, "f32", std::vector<double>(80 * 4)};
    // The stored scan has one flip at 0.5.
    panel.input.states["flip_scan"] = nlohmann::json::array({
        panel.input.run, "100 1 32 72 linear", "0.5 4 9 0.51 3.2",
        "0 1 0 0 0 0 0 0 4 0 0 0 0 0", "1 0 1 0 0 0 0 0 0 0 0 0 0 4"});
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

// Panel bodies from the finished demo at default zoom, after blueprint_panel_bands removes the header and margins.
// The first size is the panel in Build at 1440 by 900 points. The second is the panel at 800 by 600 points.
TEST_CASE("Decision Boundary omits titles that do not fit above the pictures") {
    for (bool build : {false, true}) {
        CAPTURE(build);
        Panel panel("morph_boundary_stage", build ? 462 : 427, build ? 608 : 344);
        panel.input.tensors["bank"] = {{280, 224}, "f32", std::vector<double>(80 * 28 * 28, 0.5)};
        panel.input.tensors["meta"] = {{80, 4}, "f32", std::vector<double>(80 * 4)};
        const auto words = panel.draw_text();
        CHECK(words.find("alpha=0.000") != std::string::npos);
        CHECK(words.find("Adigit") == std::string::npos);
        CHECK(words.find("Blendedx(") == std::string::npos);
    }
}

TEST_CASE("Digit Probe keeps the first scale number when the second would cover it") {
    for (bool build : {false, true}) {
        CAPTURE(build);
        Panel panel("mnist_transform_probe", build ? 472 : 437, build ? 608 : 344);
        panel.input.can_evaluate = panel.input.app_evaluates = false;
        panel.input.series["loss"] = {{400}, {0.1}};
        panel.input.viewer_only = true;
        panel.input.tensors["labels"] = {{512}, "f32", std::vector<double>(512, 7)};
        for (int page = 0; page < 8; ++page)
            panel.input.tensors["images_" + std::to_string(page)] = {{64, 784}, "f32", std::vector<double>(64 * 784)};
        // A 27 by 27 cover has four positions. Each cell stores class 7 and a float probability of 0.1 or 0.2.
        panel.input.states["shown_map"] = nlohmann::json::array({
            panel.input.run, "1 0 7 27 27 400", "73dcccccd73e4ccccd", "73dcccccd73e4ccccd"});
        const auto words = panel.draw_text();
        CHECK(words.find("0.100000001") != std::string::npos);
        CHECK((words.find("0.200000003") != std::string::npos) == build);
    }
}

TEST_CASE("Test Digit Inspector shows the matrix labels only when they fit") {
    for (bool build : {false, true}) {
        CAPTURE(build);
        Panel panel("mnist_digit_inspector", build ? 265 : 244, build ? 577 : 314);
        auto& input = panel.input;
        input.step = input.cursor.step = input.cursor.latest = 400;
        input.tensors["labels"] = input.tensors["selected_labels"] = {{1}, "f32", {0}};
        input.tensors["logits"] = input.tensors["trajectory"] = {{1, 10}, "f32", std::vector<double>(10)};
        input.tensors["trajectory"].steps = {400};
        input.tensors["image_top"] = input.tensors["image_bot"] = {{392}, "f32", std::vector<double>(392)};
        input.series["accuracy"] = {{400}, {1}};
        const auto words = panel.draw_text();
        CHECK((words.find("Confusion") != std::string::npos) == build);
        CHECK((words.find("Predicted") != std::string::npos) == build);
        CHECK((words.find("True(0top..9)") != std::string::npos) == build);
    }
}
