#include "runtime/blueprint_runtime/tests/blueprint_shot_support.h"
TEST_SUITE("gpu") {
TEST_CASE("caliper-blueprint-shot renders UI piece GPU scene.begin + scene.points + overlay") {
    if (!canvas()) return;
    const std::string root = fresh_dir("shot-ui-scene-view");
    const fs::path ws = fs::path(root) / "workspace";
    fs::create_directories(ws);

    constexpr const char* kPieceToml =
        "name = \"shot_gpu_scene\"\n"
        "version = 1\n"
        "description = \"UI piece with GPU scene.begin viewport.\"\n"
        "\n"
        "[ui]\n"
        "frame_ms = 4.0\n";
    constexpr const char* kPieceLuau =
        "--!strict\n"
        "local function draw(_ctx: UiContext): ()\n"
        "    if scene.begin(\"vp\", 320, 320, { center_x = 0.0, center_y = 0.0, half_height = 1.0, y_down = false, interactive = false }) then\n"
        "        scene.points(\"dots\", {\n"
        "            xs = { 0.0 },\n"
        "            ys = { 0.0 },\n"
        "            color = theme.rgba(240, 30, 30, 255),\n"
        "            size = 44.0,\n"
        "        })\n"
        "        local px, py = scene.world_to_pixels(0.5, 0.5)\n"
        "        scene.draw_circle_filled(px, py, 16.0, theme.rgba(30, 230, 70, 255))\n"
        "        scene.finish()\n"
        "    end\n"
        "end\n"
        "return { draw = draw }\n";

    write_text_file(ws / "pieces" / "shot_gpu_scene" / "1" / "piece.toml", kPieceToml);
    write_text_file(ws / "pieces" / "shot_gpu_scene" / "1" / "ui.luau", kPieceLuau);

    const caliper_builder::FoundPiece found = caliper_builder::find_piece(
        caliper_builder::PieceLibrary::builtin(), ws.string(), caliper_builder::blueprint::Blueprint{},
        caliper_builder::blueprint::PieceFrom::workspace, "shot_gpu_scene", 1);
    REQUIRE_MESSAGE(found.error.ok(), found.error.code << ": " << found.error.message);
    const std::string hash = caliper_builder::programs::piece_hash(found.piece);

    const std::string bp_toml =
        "caliper_blueprint = 4\n"
        "\n"
        "[instrument]\n"
        "title = \"UI Scene Shot\"\n"
        "\n"
        "[[panel]]\n"
        "id = \"main\"\n"
        "primitive = \"ui\"\n"
        "title = \"GPU View\"\n"
        "\n"
        "[[program]]\n"
        "id = \"gpu_ui\"\n"
        "title = \"GPU View\"\n"
        "piece = { name = \"shot_gpu_scene\", version = 1, from = \"workspace\", hash = \"" +
        hash +
        "\" }\n"
        "panel = \"main\"\n"
        "\n"
        "[layout]\n"
        "panel = \"main\"\n";

    const fs::path bp_file = ws / "ui_scene.blueprint.toml";
    write_text_file(bp_file, bp_toml);

    const std::string out_png = root + "/ui-scene.png";
    const auto r = run_shot({"--blueprint", bp_file.string(), "--size", "480x420", "--frames", "2", "--out", out_png});
    INFO(r.err);
    REQUIRE(r.status.success());

    const Image img = load(out_png);
    CHECK(img.w == 480);
    CHECK(img.h == 420);
    CHECK(img.count(near(sternbild::col::status_error, 4)).n == 0);
    const auto red = img.count([](uint32_t rgb) {
        const int r = int(rgb & 0xff), g = int((rgb >> 8) & 0xff), b = int((rgb >> 16) & 0xff);
        return r > 180 && g < 80 && b < 80;
    });
    const auto green = img.count([](uint32_t rgb) {
        const int r = int(rgb & 0xff), g = int((rgb >> 8) & 0xff), b = int((rgb >> 16) & 0xff);
        return g > 170 && r < 90 && b < 110;
    });
    CHECK(red.n > 300);
    CHECK(green.n > 300);
}
}
