// The same range and colormap must reach the source and array paths of ui.image.
#include "runtime/interface_engine/ui_image_raster.h"

#include "../../../../tests/support/interface_engine/test_backend.h"
#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_colormap.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_raw_source.h"
#include "runtime/interface_engine/ui_vm.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string_view>

namespace {

struct Images : caliper_ui::test::Backend {
    caliper_ui::UiSourceImageRequest source;
    caliper_ui::UiImageOptions array;
    std::uint32_t pixel = 0;

    caliper_ui::UiCanvasInput image_source(
        std::string_view, const caliper_ui::UiSourceImageRequest& request, float, float) override {
        source = request;
        return {};
    }

    caliper_ui::UiCanvasInput image_ex(
        std::string_view, int, int, const std::uint32_t* pixels, float, float,
        const caliper_ui::UiImageOptions& options) override {
        array = options;
        pixel = pixels[0];
        return {};
    }
};

}  // namespace

TEST_CASE("source and array images map the midpoint of the same explicit range") {
    caliper_ui::UiVm vm;
    REQUIRE(vm.load(R"luau(
return { draw = function(_ctx: UiContext): ()
    local options = { colormap = "magma", min = 2, max = 6, selectable = false }
    ui.image("source", "samples", options)
    ui.image("array", {4}, 1, 1, options)
end }
)luau"));
    const std::uint8_t value = 4;
    caliper_ui::UiFrameInput input;
    auto& raw = input.raw_sources["samples"];
    raw.dtype = caliper_ui::UiRawDType::u8;
    raw.shape = {1, 1};
    raw.data = &value;
    raw.byte_len = sizeof(value);

    Images images;
    REQUIRE(vm.frame(input, images).ok());
    REQUIRE(images.source.colormap == "magma");
    CHECK(images.source.min_val == 2);
    CHECK(images.source.max_val == 6);
    CHECK_FALSE(images.source.selectable);
    CHECK(images.array.colormap == images.source.colormap);
    CHECK(images.array.min_val == images.source.min_val);
    CHECK(images.array.max_val == images.source.max_val);
    CHECK(images.array.selectable == images.source.selectable);
    std::uint32_t expected = 0;
    REQUIRE(caliper_ui::evaluate_ui_colormap(images.source.colormap, 0.5, &expected));
    CHECK(images.pixel == expected);
}
