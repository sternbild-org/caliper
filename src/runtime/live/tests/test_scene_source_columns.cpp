// Scene coordinates and packed colors must match the fields of the source.
#include "runtime/live/scene_source_columns.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace caliper_live_views {

TEST_CASE("a scene reads named axes and a packed color from complete records") {
    struct Row {
        float y;
        std::int32_t x;
        std::uint32_t color;
    };
    const Row row{2.5f, -3, 0x80402010u};
    caliper_ui::UiRawSource src;
    src.shape = {2};
    src.data = reinterpret_cast<const std::uint8_t*>(&row);
    src.byte_len = src.row_stride = sizeof(row);
    src.column_names = {"y", "x", "color"};
    src.field_offsets = {offsetof(Row, y), offsetof(Row, x), offsetof(Row, color)};
    src.field_dtypes = {caliper_ui::UiRawDType::f32, caliper_ui::UiRawDType::i32, caliper_ui::UiRawDType::u32};

    std::size_t rows, cols, x, color;
    REQUIRE(source_table_dims(src, &rows, &cols));
    CHECK(rows == 1);
    CHECK(cols == 3);
    REQUIRE(resolve_default_axis_column(src, {}, cols, "x", 0, &x));
    CHECK(read_source_cell(src, 0, x, cols) == row.x);
    caliper_ui::UiColumnRef ref;
    ref.index_1based = 3;
    REQUIRE(resolve_source_column(src, ref, cols, &color));
    CHECK(read_source_u32(src, 0, color, cols) == row.color);
}

TEST_CASE("a scene reads Boolean and missing cells in a JSON table") {
    const nlohmann::json table = {{1, true}, {2}};
    caliper_ui::UiRawSource src;
    src.table_rows = &table;
    std::size_t rows, cols;
    REQUIRE(source_table_dims(src, &rows, &cols));
    CHECK(rows == 2);
    CHECK(cols == 2);
    CHECK(read_source_cell(src, 0, 1, cols) == 1);
    CHECK(std::isnan(read_source_cell(src, 1, 1, cols)));
}

}  // namespace caliper_live_views
