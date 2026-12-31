// The display owns the title and the input to Stop while a worker draws a UI piece.
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_data.h"
#include "runtime/interface_engine/ui_input.h"
#include "runtime/interface_engine/ui_piece_context_scope.h"
#include "support/headless_landing_ui.h"
#include "support/interface_engine/test_clock.h"

#include <compute/programs/pieces.h>
#include <doctest/doctest.h>
#include <implot.h>
#include <implot3d.h>

#include <algorithm>
#include <cmath>
#include <thread>
#include <tuple>

namespace {
using namespace caliper_host;
namespace bp = caliper_builder::blueprint;

struct ScriptPanel : BlueprintPanelSource {
    caliper_ui::UiPieceContextScope restore;
    HeadlessLandingUi ui;
    BlueprintTextures textures;
    BlueprintRuntime runtime{textures, /*live_pieces=*/true};
    std::optional<caliper_ui::UiPanelDrawOutput> output;

    explicit ScriptPanel(const char* script, bool tab = false) {
        ImPlot::SetCurrentContext(ImPlot::CreateContext());
        ImPlot3D::SetCurrentContext(ImPlot3D::CreateContext());
        auto page = blueprint_test::one_panel("[[source]]\nid = 'scores'\ncatalog = 'live:scores'",
            std::string("title = 'Scores'\nprimitive = 'ui'\nbind = { values = 'scores' }") +
            (tab ? "\n[[panel]]\nid = 'other'\nprimitive = 'ui'\ntitle = 'Other'\n[layout]\ntabs = ['p', 'other']" : ""));
        bp::Piece piece;
        piece.name = "scores";
        piece.version = 1;
        piece.ui = bp::Ui{};
        piece.files["ui.luau"] = script;
        piece.hash = caliper_builder::programs::piece_hash(piece);
        page.pieces.push_back(piece);
        auto& program = page.programs.emplace_back();
        program.id = "scores_ui";
        program.panel = "p";
        program.piece = bp::PieceRef{piece.name, piece.version, piece.hash, bp::PieceFrom::inline_piece};
        runtime.set_source(this);
        runtime.set_blueprint(page);
    }

    ~ScriptPanel() {
        ImPlot3D::DestroyContext();
        ImPlot::DestroyContext();
    }

    caliper_builder::PanelData resolve(const bp::Blueprint&, std::string_view panel) override {
        auto data = blueprint_test::data({}, bp::Primitive::ui, std::string(panel));
        data.sources = {{"scores", "values", caliper::SourceState::ready, 40}};
        return data;
    }
    std::uint64_t revision() const override { return 1; }

    void draw() {
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(size);
        ImGui::Begin("Scores", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        runtime.draw(ImRect({0, 0}, size), house_blueprint_look());
        ImGui::End();
        output = runtime.ui_panel_output("p");
        REQUIRE(output);
        REQUIRE_MESSAGE(output->error.ok(), output->error.message);
    }

    void frame() {
        std::this_thread::yield();
        ui.frame([&] { draw(); });
    }

    void until(bool caliper_ui::UiPanelDrawOutput::*state) {
        do frame(); while (!((*output).*state));
    }

    ImRect widget(std::string_view label) const {
        CAPTURE(label);
        const auto& items = output->widgets;
        const auto match = [&](const auto& item) { return item.label == label; };
        REQUIRE(std::count_if(items.begin(), items.end(), match) == 1);
        const auto& r = std::find_if(items.begin(), items.end(), match)->rect;
        return {r[0], r[1], r[0] + r[2], r[1] + r[3]};
    }

    void click(std::string_view label) {
        const ImRect r = widget(label);
        const float box[] = {r.Min.x, r.Min.y, r.GetWidth(), r.GetHeight()};
        ui.click_center(box, [&] { draw(); });
    }

    ImRect header() const {
        if (!runtime.layout().tabs.empty()) {
            const auto& bar = runtime.layout().tabs.front().bar;
            return {bar.x, bar.y, bar.right(), bar.bottom()};
        }
        const auto& links = runtime.last_draw_links();
        auto strip = links.panel_rects.at("p");
        strip.Max.y = links.panel_content_rects.at("p").Min.y;
        return strip;
    }

    // The active key has a solid parchment face. The label alone uses a font texture.
    bool active() const {
        const auto button = widget("more");
        for (const auto* list : ImGui::GetDrawData()->CmdLists)
            for (const auto& v : list->VtxBuffer)
                if (v.pos.x == button.Min.x && v.pos.y == button.Min.y &&
                    v.col == ImGui::GetColorU32(sternbild::col::parchment)) return true;
        return false;
    }

    // Compare the title and step glyphs at their screen positions. Include every layer
    // because a later plate can cover the text even when the glyphs are still present.
    auto title() const {
        ImRect strip = header();
        for (const auto& item : output->widgets)
            if (item.label == "more") strip.Max.x = item.rect[0];
        std::vector<std::tuple<float, float, float, float, ImU32>> vertices;
        for (const auto* list : ImGui::GetDrawData()->CmdLists)
            for (const auto& v : list->VtxBuffer)
                if (strip.Contains(v.pos)) vertices.emplace_back(v.pos.x, v.pos.y, v.uv.x, v.uv.y, v.col);
        return vertices;
    }
};

TEST_CASE("a script draw keeps the title and step until it publishes") {
    bool tab = false;
    SUBCASE("Panel title") {}
    SUBCASE("Tab bar") { tab = true; }
    // Each 256-square image exceeds kTextureUploadMinPixels and needs a renderer
    // request. Return to the display after each request.
    ScriptPanel panel(R"(
        local pixels = table.create(256 * 256, 0.5)
        return { draw = function(_ctx: UiContext)
            ui.image("red", pixels, 256, 256)
            ui.image("green", pixels, 256, 256)
            ui.image("blue", pixels, 256, 256)
        end }
    )", tab);
    panel.until(&caliper_ui::UiPanelDrawOutput::published);
    REQUIRE(panel.output->shown_step == 40);
    ScopedLiveWaitClock wait;
    wait.clock.on_await = [](auto) { return false; };
    const auto title = panel.title();
    REQUIRE_FALSE(title.empty());
    const auto button = panel.widget("more");
    int held = 0;
    do {
        panel.frame();
        if (panel.output->running) ++held;
        REQUIRE(panel.output->shown_step == 40);
        REQUIRE(panel.title() == title);
        const auto more = panel.widget("more");
        CHECK(more.Min.x == button.Min.x);
        CHECK(more.Min.y == button.Min.y);
        CHECK(panel.active() == panel.output->running);
    } while (!panel.output->published);
    CHECK(held > 1);  // Compare consecutive held frames as well as both publications.
}

TEST_CASE("the panel menu stops a script before its first complete frame") {
    ScriptPanel panel("while true do end\nreturn { draw = function(_ctx: UiContext) end }");
    panel.until(&caliper_ui::UiPanelDrawOutput::running);
    const auto button = panel.widget("more");
    panel.click("more");
    panel.frame();
    panel.click("Stop");
    panel.frame();
    CHECK(panel.output->stopped);
    CHECK_FALSE(panel.output->published);
    CHECK_FALSE(panel.output->running);
    CHECK(panel.widget("more").Min.x == button.Min.x);
    CHECK_FALSE(panel.active());
    CHECK(panel.ui.ctx->OpenPopupStack.empty());
    CHECK(panel.output->widgets.size() == 1);
    panel.click("more");
    panel.frame();
    REQUIRE(panel.widget("Restart").Min.y >= panel.widget("Stop").Max.y);
    panel.click("Stop");
    CHECK(panel.output->stopped);
    CHECK(panel.widget("Stop").GetWidth() > 0);  // The disabled item leaves the popup open.
    panel.click("Restart");
    panel.until(&caliper_ui::UiPanelDrawOutput::running);
    CHECK_FALSE(panel.output->stopped);
    CHECK(panel.active());
}

TEST_CASE("Stop in the title menu works over a script popup") {
    ScriptPanel panel(R"(
        return { draw = function(ctx: UiContext)
            ui.combo("Mode", 1, {"One", "Two"})
            if ctx.can_evaluate then while true do end end
        end }
    )");
    panel.runtime.set_model_evaluation_available(false);
    panel.until(&caliper_ui::UiPanelDrawOutput::published);
    panel.click("Mode");
    while (!caliper_ui::UiPieceInput::popup_owner(*panel.ui.ctx)) panel.frame();
    panel.runtime.set_model_evaluation_available(true);
    panel.until(&caliper_ui::UiPanelDrawOutput::running);
    REQUIRE(caliper_ui::UiPieceInput::popup_owner(*panel.ui.ctx));
    panel.click("more");
    panel.frame();
    panel.click("Stop");
    panel.frame();
    CHECK(panel.output->stopped);
    CHECK(panel.output->kept_last_good_frame);
    CHECK_FALSE(caliper_ui::UiPieceInput::popup_owner(*panel.ui.ctx));
}

TEST_CASE("the elapsed time keeps the menu padding on a page without window padding") {
    ScriptPanel panel("while true do end\nreturn { draw = function(_ctx: UiContext) end }");
    // The browser page fills its work area. Its zero inset can clip the time unit as the digits change.
    ImGui::GetStyle().WindowPadding = {0, 0};
    panel.until(&caliper_ui::UiPanelDrawOutput::running);
    panel.click("more");
    panel.frame();
    REQUIRE_FALSE(panel.ui.ctx->OpenPopupStack.empty());
    const auto* menu = panel.ui.ctx->OpenPopupStack.back().Window;
    REQUIRE(menu);
    CHECK(menu->WindowPadding.x == sternbild::menu_padding().x);
    CHECK(menu->WindowPadding.y == sternbild::menu_padding().y);
}

TEST_CASE("the menu stays to the right of the step after a complete draw") {
    ScriptPanel panel("return { draw = function(_ctx: UiContext) ui.text('Ready') end }");
    panel.until(&caliper_ui::UiPanelDrawOutput::published);
    CHECK_FALSE(panel.output->running);
    const auto button = panel.widget("more");
    CHECK(panel.header().Contains(button));
    CHECK(button.Max.x == std::floor(panel.header().Max.x - ImGui::GetStyle().FramePadding.x));
    CHECK_FALSE(panel.active());
    panel.click("more");
    panel.frame();
    panel.click("Stop");
    CHECK_FALSE(panel.output->stopped);
    CHECK(panel.widget("Stop").GetWidth() > 0);
}
}  // namespace
