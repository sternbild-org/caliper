// Headless plot input on the frame thread. Each subcase owns its contexts
// and checks the command outbox after a click on the drawn text.
#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "support/headless_landing_ui.h"

#include <doctest/doctest.h>
#include <implot.h>

#include <memory>

TEST_CASE("only label and marker text takes a pick in a 2-D plot") {
    namespace cb = caliper_builder;
    using Kind = cb::blueprint::AnnotationKind;
    HeadlessLandingUi ui;
    std::unique_ptr<ImPlotContext, decltype(&ImPlot::DestroyContext)> plot(ImPlot::CreateContext(), ImPlot::DestroyContext);
    cb::blueprint::Blueprint bp;
    auto& panel = bp.panels.emplace_back();
    panel.id = "plot";
    panel.primitive = cb::blueprint::Primitive::series;
    auto& mark = panel.annotations.emplace_back();
    mark.id = "peak";
    mark.text.emplace().format = "A";
    SUBCASE("threshold") {
        mark.kind = Kind::threshold;
        mark.axis = "x";
        mark.value = 0.5;
    }
    SUBCASE("band") {
        mark.kind = Kind::band;
        mark.axis = "y";
        mark.range = {0.25, 0.75};
    }
    SUBCASE("label") {
        mark.kind = Kind::label;
        mark.at = {0.5, 0.5};
    }
    SUBCASE("marker") {
        mark.kind = Kind::marker;
        mark.at = {0.5, 0.5};
    }

    const cb::PageFrame frame;
    std::vector<cb::CommandInvocation> commands;
    const caliper_host::BlueprintFrameInput input{bp, frame, commands};
    ImRect letter(ImGui::GetIO().DisplaySize, ImVec2(0, 0));
    const auto draw = [&] {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Plot", nullptr, ImGuiWindowFlags_NoDecoration);
        REQUIRE(ImPlot::BeginPlot("##series", ImVec2(-1, -1), ImPlotFlags_CanvasOnly));
        ImPlot::SetupAxesLimits(0, 1, 0, 1);
        ImPlot::SetupFinish();
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) REQUIRE(ImPlot::IsPlotHovered());
        auto& vertices = ImPlot::GetPlotDrawList()->VtxBuffer;
        const int start = vertices.Size;
        caliper_host::draw_plot_annotations(panel, input);
        // Use the glyph in the draw list because placement depends on the font and plot bounds.
        const auto* glyph = ImGui::GetFontBaked()->FindGlyph('A');
        for (int i = start; i < vertices.Size; ++i) {
            const auto& v = vertices[i];
            if ((v.uv.x == glyph->U0 || v.uv.x == glyph->U1) && (v.uv.y == glyph->V0 || v.uv.y == glyph->V1))
                letter.Add(v.pos);
        }
        ImPlot::EndPlot();
        ImGui::End();
    };
    ui.frame(draw);
    REQUIRE_FALSE(letter.IsInverted());
    const float rect[] = {letter.Min.x, letter.Min.y, letter.GetWidth(), letter.GetHeight()};
    ui.click_center(rect, draw);
    if (mark.kind == Kind::label || mark.kind == Kind::marker) {
        REQUIRE(commands.size() == 1);
        CHECK(commands.front().name == "annotation.pick");
        CHECK(commands.front().args.at("id") == mark.id);
    } else {
        CHECK(commands.size() == 0);
    }
}
