// Compare the points of a plot with the values in its source.
#include "runtime/interface_engine/ui_point_source.h"

#include "runtime/interface_engine/ui_backend.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>

namespace caliper_ui {

TEST_CASE("a 2-D plot skips nonfinite rows and uses only complete rows of the tensor") {
    const float data[] = {3, 7, std::numeric_limits<float>::quiet_NaN(), 4, 1};
    UiPlotSourcePoints pts;
    pts.source.shape = {3, 2};
    pts.source.data = reinterpret_cast<const std::uint8_t*>(data);
    pts.source.byte_len = sizeof(data);
    int count = 0;
    source_points(pts, false, 42, [&](double x, double y, double z, std::uint32_t color, float scale) {
        ++count;
        CHECK(x == 3);
        CHECK(y == 7);
        CHECK(z == 0);
        CHECK(color == 42);
        CHECK(scale == 1);
    });
    CHECK(count == 1);
}

TEST_CASE("a 3-D plot reads named fields, one-based columns and the packed color of a table") {
    struct Row { float z, y, x, size; std::uint32_t color; };
    const Row row{9, 4, 2, 0.5f, 0x12345678u};
    UiPlotSourcePoints pts;
    pts.source.data = reinterpret_cast<const std::uint8_t*>(&row);
    pts.source.byte_len = pts.source.row_stride = sizeof(row);
    pts.source.field_offsets = {0, 4, 8, 12, 16};
    pts.source.column_names = {"z", "y", "x", "size", "color"};
    pts.x.name = "x";
    pts.y.index_1based = 2;
    pts.z.name = "z";
    pts.size_col.name = "size";
    pts.color_col.name = "color";
    int count = 0;
    source_points(pts, true, 0, [&](double x, double y, double z, std::uint32_t color, float scale) {
        ++count;
        CHECK(x == row.x);
        CHECK(y == row.y);
        CHECK(z == row.z);
        CHECK(color == row.color);
        CHECK(scale == row.size);
    });
    CHECK(count == 1);
}

}  // namespace caliper_ui
