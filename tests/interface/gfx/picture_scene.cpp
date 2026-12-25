// The wire fixtures and the readback order also serve the draw parity tests.
#include "interface/draw_parity/scene_parity.h"
#include "support/gfx/picture_compare.h"
#include "support/gfx/picture_device.h"
#include "support/scene/batch_kind_rows.h"
#include "support/scene/surface_row_fixture.h"

namespace {
namespace gfx = caliper_gfx;
namespace fixtures = primitive_fixtures;
using caliper_live_views::SceneView;
using picture_test::Bytes;

// The textured card follows the other layers in the camera's pixel space.
// Its mesh and texels match the through-late fixture in gfx_scene_view.cpp.
fixtures::Fixture through_late() {
    auto scene = fixtures::through();
    scene.name = "through-late";
    const std::vector<float> positions{20, 14, 46, 14, 46, 32, 20, 14, 46, 32, 20, 32};
    const std::vector<float> uv{0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
    std::vector<std::uint32_t> texture;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) texture.push_back(fixtures::RGBA(90 + 40 * x, 200 - 30 * y, 120));
    auto card = scene.update("rig/left/card", CALIPER_NET_PART_MESH);
    card.arrays.push_back(scene.section("positions", CALIPER_NET_DTYPE_F32, {6, 2}, positions));
    card.arrays.push_back(scene.section("uvs", CALIPER_NET_DTYPE_F32, {6, 2}, uv));
    card.arrays.push_back(scene.section("texture", CALIPER_NET_DTYPE_U8, {4, 4, 4}, texture));
    scene.messages.push_back(card);
    return scene;
}

// DemoMessages in gfx_scene_view.cpp draws this surface with its box,
// path and marker. The heights supply both the Z range and the color range.
fixtures::Fixture landscape() {
    using caliper_net::Json;
    const scene_fixtures::SurfaceRowFixture f;
    fixtures::Fixture scene;
    scene.name = "landscape";
    scene.info = {CALIPER_NET_SPACE_3D, "+z", ""};
    caliper_net::wire::SceneClear reset;
    reset.sub = 1;
    reset.view = scene.name;
    reset.seq = ++scene.seq;
    reset.reset = reset.state = true;
    scene.messages.push_back(reset);

    auto box = scene.update("box", CALIPER_NET_PART_LINES, true);
    box.params.set("mode", CALIPER_NET_LINES_SEGMENTS);
    box.params.set("color", fixtures::rgba(f.kBoxRgba));
    box.params.set("width", Json(double(f.kBoxWidth)));
    box.arrays.push_back(scene.section("positions", CALIPER_NET_DTYPE_F32, {int64_t(f.box.size() / 3), 3}, f.box));
    scene.messages.push_back(box);

    auto mesh = scene.update("surface", CALIPER_NET_PART_MESH);
    mesh.params.set("colormap", Json(int(f.kColormap)));
    mesh.params.set("flags", Json(0));
    mesh.params.set("vmin", Json(double(f.vmin)));
    mesh.params.set("vmax", Json(double(f.vmax)));
    Json stats = Json::array();
    for (float v : {f.vmin, f.vmax, -1.0f, 1.0f, -1.0f, 1.0f, f.vmin, f.vmax}) stats.push(Json(double(v)));
    mesh.params.set("stats", stats);
    const auto count = int64_t(f.values.size());
    mesh.arrays.push_back(scene.section("positions", CALIPER_NET_DTYPE_F32, {count, 3}, f.positions));
    mesh.arrays.push_back(scene.section("indices", CALIPER_NET_DTYPE_I32, {f.kTriangles, 3}, f.indices));
    mesh.arrays.push_back(scene.section("values", CALIPER_NET_DTYPE_F32, {count}, f.values));
    scene.messages.push_back(mesh);

    auto path = scene.update("path", CALIPER_NET_PART_LINES);
    path.params.set("mode", CALIPER_NET_LINES_STRIPS);
    path.params.set("color", fixtures::rgba(f.kPathRgba));
    path.params.set("width", Json(double(f.kPathWidth)));
    path.arrays.push_back(scene.section("positions", CALIPER_NET_DTYPE_F32, {f.kPathVertices, 3}, f.path));
    path.arrays.push_back(scene.section<int32_t>("strip_lengths", CALIPER_NET_DTYPE_I32, {1}, {f.kPathVertices}));
    scene.messages.push_back(path);

    auto marker = scene.update("marker", CALIPER_NET_PART_POINTS);
    marker.params.set("color", fixtures::rgba(f.kMarkerRgba));
    marker.arrays.push_back(scene.section<float>("positions", CALIPER_NET_DTYPE_F32, {1, 3},
                                                  {f.marker[0], f.marker[1], f.marker[2]}));
    scene.messages.push_back(marker);
    return scene;
}

void check_picture(gfx::Backend& backend, SceneView& view, const char* profile, const char* file, int interior_gap) {
    const int size = int(view.width());
    REQUIRE(view.height() == view.width());
    CHECK(view.shape_counts().pieces > 0);
    std::string error;
    Bytes color, ids;
    REQUIRE_MESSAGE(view.read_pixels(&color, &error), error);
    auto target = view.id_target();
    REQUIRE(target);
    auto read = backend.read_texture(target, 0, 0, size, size);
    REQUIRE_MESSAGE(read, backend.last_error());
    REQUIRE(backend.wait(backend.last_use(target)));
    REQUIRE(backend.take_readback(read, &ids));
    REQUIRE(ids.size() == std::size_t(size) * size * 8);
    picture_test::compare(profile, "scene_view", file, size, color, scene_parity::pair_ids(ids, ids.size() / 8),
                          picture_test::Rule::scene, interior_gap);
}

void scenes(gfx::Backend& backend, const gfx::ProgramDesc* programs, const char* profile) {
    auto cases = scene_parity::fixtures();
    cases.push_back(through_late());
    cases.push_back(landscape());
    const auto draw = [&](const char* name, const char* file, bool selected = false) {
        CAPTURE(name);
        auto fixture = std::find_if(cases.begin(), cases.end(), [&](const auto& f) { return f.name == name; });
        REQUIRE(fixture != cases.end());
        primitive_rows::Row row;
        row.fixture = *fixture;
        SceneView view(backend, programs);
        std::string error;
        REQUIRE_MESSAGE(view.init(&error), error);
        if (fixture->name == "landscape") {
            using Surface = scene_fixtures::SurfaceRowFixture;
            REQUIRE_MESSAGE(row.draw(view, Surface::kSize, Surface::kClear), row.error);
            CHECK(view.shape_counts().pieces == 4);
        } else {
            REQUIRE_MESSAGE(row.draw(view), row.error);
        }
        if (selected) {
            constexpr float s = fixtures::kSize;
            REQUIRE(view.select_polygon({0, 0, s, 0, s, s, 0, s}) != "{}");
            REQUIRE_MESSAGE(view.render(fixtures::kSize, fixtures::kSize, 1.0f, fixtures::kClear, &error), error);
            CHECK(view.highlighted() > 0);
            CHECK(view.shape_counts().marks > 0);
        }
        // gfx_scene_view.cpp allows one level for the bilinear image filter
        // and for the alpha blend of a selection. Other interiors are exact.
        check_picture(backend, view, profile, file, selected || fixture->name == "images" ? 1 : 0);
    };
    draw("arrows", "compare-000.png");
    draw("boxes", "compare-001.png");
    draw("edges", "compare-002.png");
    draw("mesh", "compare-003.png");
    draw("cameras", "compare-004.png");
    draw("through", "compare-005.png");
    draw("images", "compare-006.png");
    draw("through-pieces", "compare-007.png");
    draw("through-late", "compare-008.png");
    draw("landscape", "compare-009.png");
    draw("boxes", "compare-010.png", true);
    draw("edges", "compare-011.png", true);
    draw("through", "compare-012.png", true);
}
}  // namespace

TEST_CASE("Scene view draws the saved wire scenes and selection highlights") {
    picture_test::with_device(scenes);
}
