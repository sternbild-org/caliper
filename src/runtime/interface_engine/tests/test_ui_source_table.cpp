// A named column selects the field type and offset in a padded row.
#include "runtime/interface_engine/ui_source_table.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>

TEST_CASE("a source table reads a signed field by name across padded rows") {
    using namespace caliper_ui;
    struct Row {
        std::uint8_t index;
        std::int16_t value;
    };
    const Row data[] = {{1, 24}, {2, -300}};
    UiRawSource source;
    source.data = reinterpret_cast<const std::uint8_t*>(data);
    source.byte_len = sizeof(data);
    source.row_stride = sizeof(Row);
    source.column_names = {"index", "value"};
    source.field_offsets = {offsetof(Row, index), offsetof(Row, value)};
    source.field_dtypes = {UiRawDType::u8, UiRawDType::i16};

    std::size_t rows = 0, cols = 0, col = 0;
    REQUIRE(read_source_plot_table_dims(source, &rows, &cols, false));
    REQUIRE(rows == 2);
    REQUIRE(cols == 2);
    UiColumnRef field;
    field.name = "value";
    REQUIRE(resolve_plot_source_col(source, field, cols, &col));
    CHECK(read_plot_source_cell(source, 1, col, cols) == -300);
}
