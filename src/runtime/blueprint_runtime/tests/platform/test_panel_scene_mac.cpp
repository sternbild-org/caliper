// Checks that Metal draws UI scene points in an offscreen panel.
#define STBI_ONLY_PNG
#include "runtime/interface_engine/luau_checks.h"
#include <stb_image.h>

#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "runtime/blueprint_runtime/blueprint_offscreen.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include "runtime/blueprint_runtime/tests/blueprint_test_canvas.h"
#include "runtime/blueprint_runtime/tests/blueprint_test_workspace.h"
#include <compute/programs/pieces.h>
#include <core/session/panel_data.h>
#include <core/blueprint/format.h>

#include <doctest/doctest.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>

using namespace caliper_host;
using namespace blueprint_test;
using nlohmann::json;
TEST_SUITE("gpu") {
TEST_CASE("panel.render: OffscreenPanelRenderer renders a ui panel with scene.begin and scene.points on Metal") {
    if (!canvas()) return;

    caliper_builder::blueprint::Piece ui_piece;
    ui_piece.name = "offscreen_scene_ui";
    ui_piece.version = 1;
    ui_piece.ui = caliper_builder::blueprint::Ui{8.0};
    ui_piece.files["ui.luau"] = R"luau(
--!strict
return {
    draw = function(_ctx: UiContext): ()
        if scene.begin("vp", 240, 180, { center_x = 0.0, center_y = 0.0, half_height = 1.0 }) then
            scene.points("pts", {
                xs = { 0.0 },
                ys = { 0.0 },
                color = theme.rgba(255, 48, 48, 255),
                size = 36.0,
            })
            scene.finish()
        end
    end,
}
)luau";
    ui_piece.hash = caliper_builder::programs::piece_hash(ui_piece);

    caliper_builder::blueprint::Blueprint bp;
    bp.version = caliper_builder::blueprint::kFormatVersion;
    caliper_builder::blueprint::Panel panel;
    panel.id = "scene_ui";
    panel.primitive = caliper_builder::blueprint::Primitive::ui;
    bp.panels.push_back(panel);
    bp.pieces.push_back(ui_piece);
    caliper_builder::blueprint::Program prog;
    prog.id = "ui_prog";
    prog.panel = "scene_ui";
    prog.piece = caliper_builder::blueprint::PieceRef{
        ui_piece.name, ui_piece.version, ui_piece.hash, caliper_builder::blueprint::PieceFrom::inline_piece};
    bp.programs.push_back(prog);

    caliper_builder::PanelData pd;
    pd.panel = "scene_ui";
    pd.primitive = caliper_builder::blueprint::Primitive::ui;

    OffscreenPanelRenderer renderer(canvas());
    const PanelPng png = renderer.render_panel(bp, pd, 320, 260);
    REQUIRE_MESSAGE(png.ok(), png.error);
    CHECK(png.width == 320);
    CHECK(png.height == 260);

    int w = 0, h = 0, ch = 0;
    unsigned char* px = stbi_load_from_memory(
        reinterpret_cast<const unsigned char*>(png.png.data()), static_cast<int>(png.png.size()), &w, &h, &ch, 4);
    REQUIRE(px != nullptr);
    CHECK(w == 320);
    CHECK(h == 260);
    Image img;
    img.w = w;
    img.h = h;
    img.px.assign(px, px + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    stbi_image_free(px);

    const auto red = img.count([](uint32_t rgb) {
        const int r = int(rgb & 0xff), g = int((rgb >> 8) & 0xff), b = int((rgb >> 16) & 0xff);
        return r > 200 && g < 80 && b < 80;
    });
    CHECK(red.n > 300);
}
}
