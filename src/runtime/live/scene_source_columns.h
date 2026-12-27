// Scene marks read coordinates and packed colors from the columns of a raw source.
// Any thread can read a complete source. The caller owns its storage and checks the row index.
// Column lookup returns false on failure. An absent cell yields NaN or zero for a packed color.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace caliper_live_views {

bool source_table_dims(const caliper_ui::UiRawSource& src, std::size_t* out_rows, std::size_t* out_cols);

bool resolve_source_column(
    const caliper_ui::UiRawSource& src,
    const caliper_ui::UiColumnRef& ref,
    std::size_t ncols,
    std::size_t* out_idx);

bool resolve_default_axis_column(
    const caliper_ui::UiRawSource& src,
    const caliper_ui::UiColumnRef& ref,
    std::size_t ncols,
    std::string_view default_name,
    std::size_t default_index_0based,
    std::size_t* out_idx);

caliper_ui::UiRawDType source_column_dtype(const caliper_ui::UiRawSource& src, std::size_t col_idx);

double read_source_cell(
    const caliper_ui::UiRawSource& src,
    std::size_t row,
    std::size_t col,
    std::size_t ncols);

std::uint32_t read_source_u32(
    const caliper_ui::UiRawSource& src,
    std::size_t row,
    std::size_t col,
    std::size_t ncols);

}  // namespace caliper_live_views
