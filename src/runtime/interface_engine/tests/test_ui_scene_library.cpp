// The same source supplies the coordinates and distinct style options for the two primitives.
#include "runtime/interface_engine/ui_scene_library.h"

#include "runtime/interface_engine/ui_vm.h"
#include "../../../../tests/support/interface_engine/test_backend.h"

#include <doctest/doctest.h>

TEST_CASE("scene points and lines keep their source options separate") {
    using namespace caliper_ui;
    struct Scene : test::Backend {
        UiSceneSourcePoints points;
        UiSceneSourceLines lines;
        void scene_points_source(std::string_view, const UiSceneSourcePoints& value) override { points = value; }
        void scene_lines_source(std::string_view, const UiSceneSourceLines& value) override { lines = value; }
    } backend;

    UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    if scene.begin("trace", 200, 160) then
        scene.points("samples", { source = "data", size_col = 3, vmin = -2 })
        scene.lines("path", { source = "data", strip = true, width = 3, vmin = -1 })
        scene.finish()
    end
end }
)luau"));
    const float values[] = {0, 1, 2, 1, 2, 4};
    UiFrameInput input;
    auto& source = input.raw_sources["data"];
    source.dtype = UiRawDType::f32;
    source.shape = {2, 3};
    source.data = reinterpret_cast<const std::uint8_t*>(values);
    source.byte_len = sizeof(values);
    REQUIRE(vm.frame(input, backend).ok());
    CHECK(backend.points.size_col.index_1based == 3);
    CHECK(backend.points.vmin == -2.0f);
    CHECK(backend.lines.vmin == -1.0f);
    CHECK(backend.lines.width == 3.0f);
    CHECK(backend.lines.strip);
}
