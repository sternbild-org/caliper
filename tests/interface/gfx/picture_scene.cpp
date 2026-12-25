// The wire fixtures and the readback order also serve the draw parity tests.
#include "interface/draw_parity/scene_parity.h"
#include "support/gfx/picture_compare.h"
#include "support/gfx/picture_device.h"
#include "support/scene/batch_kind_rows.h"

namespace {
namespace gfx = caliper_gfx;
namespace fixtures = primitive_fixtures;
using caliper_live_views::SceneView;
using picture_test::Bytes;

void check_picture(gfx::Backend& backend, SceneView& view, const char* file, int interior_gap) {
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
    picture_test::compare("scene_view", file, size, color, scene_parity::pair_ids(ids, ids.size() / 8),
                          picture_test::Rule::scene, interior_gap);
}

void scenes(gfx::Backend& backend, const gfx::ProgramDesc* programs) {
    const auto cases = scene_parity::fixtures();
    const auto draw = [&](const char* name, const char* file, bool selected = false) {
        CAPTURE(name);
        auto fixture = std::find_if(cases.begin(), cases.end(), [&](const auto& f) { return f.name == name; });
        REQUIRE(fixture != cases.end());
        primitive_rows::Row row;
        row.fixture = *fixture;
        SceneView view(backend, programs);
        std::string error;
        REQUIRE_MESSAGE(view.init(&error), error);
        REQUIRE_MESSAGE(row.draw(view), row.error);
        if (selected) {
            constexpr float s = fixtures::kSize;
            REQUIRE(view.select_polygon({0, 0, s, 0, s, s, 0, s}) != "{}");
            REQUIRE_MESSAGE(view.render(fixtures::kSize, fixtures::kSize, 1.0f, fixtures::kClear, &error), error);
            CHECK(view.highlighted() > 0);
            CHECK(view.shape_counts().marks > 0);
        }
        // gfx_scene_view.cpp allows one level for the bilinear image filter
        // and for the alpha blend of a selection. Other interiors are exact.
        check_picture(backend, view, file, selected || fixture->name == "images" ? 1 : 0);
    };
    draw("arrows", "compare-000.png");
    draw("boxes", "compare-001.png");
    draw("cameras", "compare-004.png");
    draw("images", "compare-006.png");
    draw("boxes", "compare-010.png", true);
    draw("edges", "compare-011.png", true);
    draw("through", "compare-012.png", true);
}
}  // namespace

TEST_CASE("Scene view draws the saved wire scenes and selection highlights") {
    picture_test::with_device(scenes);
}
