// Scene notes and point labels in a headless viewport.
#include "runtime/live/viewport_overlays.h"

#include "compute/gfx/recording_backend.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/live_views_scene.h"
#include "runtime/live/scene_overlays.h"
#include "runtime/scene/labels.h"
#include "../../../../tests/support/scene/scene_fixtures.h"

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>

TEST_CASE("the frame retains a viewport note after the scene closes") {
    auto* previous = ImGui::GetCurrentContext();
    auto* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.DisplaySize = ImVec2(640, 480);
    ImGui::NewFrame();
    {
        caliper_gfx::RecordingBackend backend;
        caliper_live_views::SceneView view(backend, nullptr);
        view.note("missing position column");
        draw_viewport_overlays(ImGui::GetForegroundDrawList(), view, {}, io.DisplaySize, {}, {});
    }
    ImGui::Render();
    CHECK(ImGui::GetDrawData()->TotalIdxCount > 0);
    ImGui::DestroyContext(context);
    ImGui::SetCurrentContext(previous);
}

namespace {

using namespace caliper_live_views;
using namespace caliper_scene;

struct LabelPanel {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    SceneOverlayInput input;
    PointLabelPositions positions;
    std::vector<DrawnLabel> drawn;

    LabelPanel() {
        ImGui::SetCurrentContext(context);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DisplaySize = ImVec2(801, 470);
        io.AddMousePosEvent(400, 235);
        ImGui::NewFrame();
        input.draw = ImGui::GetForegroundDrawList();
        input.drawn = &drawn;
        input.positions = &positions;
        input.ink = IM_COL32_WHITE;
    }

    ~LabelPanel() {
        ImGui::EndFrame();
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(previous);
    }

    void draw(const std::vector<LabelAnchor>& labels) {
        input.labels = &labels;
        draw_scene_overlays(input);
    }
};

std::vector<LabelAnchor> project(const Batch& points, double shift = 0) {
    SceneTree tree(Space::k2D);
    REQUIRE(tree.set_classes({{0, "Copper"}, {1, "Aqua"}}));
    REQUIRE(tree.set_batch(tree.ensure("cloud"), points));
    tree.update();
    PanZoom camera;
    camera.half_height = 0.68;
    camera.center[1] = shift;
    return project_labels(tree, camera, 801, 470);
}

}  // namespace

TEST_CASE("scene class labels clear all fourteen point marks and each other") {
    LabelPanel panel;
    const float xy[] = {-1, -.65f, 1, .65f, -.28f, .08f, -.18f, .02f, -.08f, -.04f, .02f, -.10f,
                        -.18f, .16f, -.08f, .10f, .02f, .04f, .12f, -.02f, -.08f, .24f, .02f, .18f,
                        .12f, .12f, .22f, .06f};
    const int ids[] = {0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 0, 1, 0, 1};
    auto points = scene_fixtures::points2(14, xy);
    points.arrays.push_back(scene_fixtures::array(Role::ClassIds, 14, sizeof(int), caliper_gfx::VertexFormat::S32, 0, ids));
    const auto labels = project(points);
    REQUIRE(labels.size() == 14);
    panel.draw(labels);
    REQUIRE(panel.drawn.size() == 14);
    const float r = default_point_size(14) / 2;
    int covered = 0, overlaps = 0;
    for (const auto& name : panel.drawn) {
        for (const auto& mark : labels)
            if (name.x0 < mark.x + r && mark.x - r < name.x1 && name.y0 < mark.y + r && mark.y - r < name.y1)
                ++covered;
        for (const auto& other : panel.drawn)
            if (&name != &other && name.x0 < other.x1 && other.x0 < name.x1 && name.y0 < other.y1 && other.y0 < name.y1)
                ++overlaps;
    }
    CHECK(covered == 0);
    CHECK(overlaps == 0);
}

TEST_CASE("a point across both rings of label positions keeps its dot and hover name") {
    LabelPanel panel;
    const float xy[] = {0, 0};
    auto point = scene_fixtures::points2(1, xy);
    point.labels = {"Copper"};
    point.size_px = 64;  // The largest point covers even the outer ring at the default font size.
    const auto before = panel.input.draw->VtxBuffer.Size;
    ImGui::LogToBuffer();
    const auto labels = project(point);
    REQUIRE(labels.size() == 1);
    panel.draw(labels);
    const std::string tooltip = panel.context->LogBuffer.c_str();
    ImGui::LogFinish();
    CHECK(panel.drawn.empty());
    CHECK(panel.input.draw->VtxBuffer.Size > before);
    for (int i = before; i < panel.input.draw->VtxBuffer.Size; ++i) {
        const auto at = panel.input.draw->VtxBuffer[i].pos;
        CHECK(std::abs(at.x - labels[0].x) < point.size_px / 2);
        CHECK(std::abs(at.y - labels[0].y) < point.size_px / 2);
    }
    CHECK(tooltip.find("Copper") != std::string::npos);
}

TEST_CASE("point names clear the projected radius of each row") {
    LabelPanel panel;
    const float xy[] = {-.4f, 0, .4f, 0};
    const float radii[] = {.01f, .1f};
    auto points = scene_fixtures::points2(2, xy);
    points.labels = {"Copper", "Aqua"};
    points.arrays.push_back(scene_fixtures::array(Role::Radii, 2, sizeof(float), caliper_gfx::VertexFormat::F32, 0, radii));
    panel.draw(project(points));
    // The larger radius spans both rings. A shared radius must protect both marks.
    REQUIRE(panel.drawn.size() == 1);
    CHECK(panel.drawn.front().text == "Copper");
    points.arrays.back() = scene_fixtures::array(Role::Radii, 1, sizeof(float), caliper_gfx::VertexFormat::F32, 0, radii + 1);
    panel.draw(project(points));
    CHECK(panel.drawn.empty());
}

TEST_CASE("a camera pan keeps a point label on the free side") {
    LabelPanel panel;
    const float xy[] = {0, -.61f};
    auto point = scene_fixtures::points2(1, xy);
    point.labels = {"Copper"};
    // The upper side is outside the clip at first. Pan one pixel at a time until both sides fit.
    for (int pixels = 0; pixels <= 8; ++pixels) {
        const auto labels = project(point, -pixels * 1.36 / 470);
        panel.draw(labels);
        REQUIRE(panel.drawn.size() == 1);
        CHECK(panel.drawn.front().y0 > labels.front().y);
    }
}

TEST_CASE("only the point that leaves a panel loses its label position") {
    LabelPanel panel;
    const float xy[] = {-.4f, -.61f, .4f, -.61f};
    auto points = scene_fixtures::points2(2, xy);
    points.labels = {"Copper", "Aqua"};
    panel.draw(project(points));
    const auto labels = project(points, -.05);
    panel.draw({labels.at(1)});
    REQUIRE(panel.drawn.size() == 1);
    CHECK(panel.drawn.front().y0 > labels[1].y);
    panel.draw(labels);
    REQUIRE(panel.drawn.size() == 2);
    CHECK(panel.drawn[0].y1 < labels[0].y);
    CHECK(panel.drawn[1].y0 > labels[1].y);
}

TEST_CASE("a marker takes precedence over the last position of a point name") {
    LabelPanel panel;
    const float xy[] = {0, 0};
    auto point = scene_fixtures::points2(1, xy);
    point.labels = {"Aqua"};
    auto labels = project(point);
    panel.draw(labels);
    REQUIRE(panel.drawn.size() == 1);
    const auto first = panel.drawn.front();
    LabelAnchor marker;
    marker.x = (first.x0 + first.x1) / 2;
    marker.y = (first.y0 + first.y1) / 2;
    marker.text = "Origin";
    labels.insert(labels.begin(), marker);
    const std::vector<bool> markers{true, false};
    panel.input.rings = panel.input.annotations = &markers;
    panel.draw(labels);
    REQUIRE(panel.drawn.size() == 2);
    for (const auto& name : panel.drawn)
        CHECK((name.x1 <= marker.x || name.x0 >= marker.x || name.y1 <= marker.y || name.y0 >= marker.y));
}
