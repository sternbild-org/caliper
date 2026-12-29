// Check the storage a caller supplies for an RGBA8 image.
#include <caliper/rgba_image.hpp>

#include <doctest/doctest.h>

#include <limits>

TEST_CASE("RGBA image needs all four channels of the final pixel") {
    caliper::embed::RgbaImage image{1, 2, {1, 2, 3, 4, 5, 6, 7}};
    CHECK(image.empty());
    image.pixels.push_back(8);
    CHECK_FALSE(image.empty());
    CHECK(image.stride_bytes() == 4);
    CHECK(image.pixel_count() == 2);
}

TEST_CASE("RGBA image rejects a row that exceeds the signed byte stride") {
    // The stride is an int and each RGBA8 pixel occupies four bytes.
    caliper::embed::RgbaImage image;
    image.width = (std::numeric_limits<int>::max)() / 4 + 1;
    image.height = 1;
    CHECK(image.stride_bytes() == 0);
    CHECK(image.pixel_count() == 0);
    CHECK(image.empty());
}
