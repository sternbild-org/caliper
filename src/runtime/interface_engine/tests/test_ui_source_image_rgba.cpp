// Check the upload bytes against the source planes without a graphics context.
#include "runtime/interface_engine/ui_source_image_rgba.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_colormap.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

TEST_CASE("the CPU upload maps finite column-major samples to row-major pixels") {
    using namespace caliper_ui;
    const float samples[] = {-2, 0, 2, std::numeric_limits<float>::quiet_NaN()};
    UiSourceImageRequest request;
    request.source.shape = {2, 2};
    request.source.dtype = UiRawDType::f32;
    request.source.data = reinterpret_cast<const std::uint8_t*>(samples);
    request.source.byte_len = sizeof(samples);
    request.col_major = true;
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba;

    REQUIRE(render_source_image_cpu_rgba(request, &width, &height, &rgba));
    const auto* lut = lookup_ui_colormap_lut(request.colormap);
    REQUIRE(lut != nullptr);
    const std::uint32_t expected[] = {lut[0], lut[255], lut[128], lut[0]};
    REQUIRE(rgba.size() == sizeof(expected));
    CHECK(std::memcmp(rgba.data(), expected, sizeof(expected)) == 0);
}

TEST_CASE("the CPU upload interleaves planar RGB and supplies opaque alpha") {
    using namespace caliper_ui;
    const float planes[][2] = {
        {0.0f, 1.0f}, {0.5f, -1.0f}, {2.0f, std::numeric_limits<float>::quiet_NaN()}};
    UiSourceImageRequest request;
    request.source.shape = {3, 1, 2};
    request.source.dtype = UiRawDType::f32;
    request.source.data = reinterpret_cast<const std::uint8_t*>(planes);
    request.source.byte_len = sizeof(planes);
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba;

    REQUIRE(render_source_image_cpu_rgba(request, &width, &height, &rgba));
    CHECK(width == 2);
    CHECK(height == 1);
    const std::vector<std::uint8_t> expected = {0, 128, 255, 255, 255, 0, 0, 255};
    CHECK(rgba == expected);
}
