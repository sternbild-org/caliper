// Read JSON cells, typed fields and dense tensor columns for scene marks.
#include "runtime/live/scene_source_columns.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>

namespace caliper_live_views {
namespace {

double json_cell_number(const nlohmann::json& c) {
    if (c.is_number())
        return c.get<double>();
    if (c.is_boolean())
        return c.get<bool>() ? 1.0 : 0.0;
    return std::numeric_limits<double>::quiet_NaN();
}

}  // namespace

bool source_table_dims(const caliper_ui::UiRawSource& src, std::size_t* out_rows, std::size_t* out_cols) {
    if (!out_rows || !out_cols)
        return false;
    if (src.table_rows && src.table_rows->is_array()) {
        const std::size_t rows = src.table_rows->size();
        std::size_t cols = src.column_names.size();
        if (cols == 0 && rows > 0 && (*src.table_rows)[0].is_array())
            cols = (*src.table_rows)[0].size();
        *out_rows = rows;
        *out_cols = cols;
        return rows > 0 && cols > 0;
    }
    if (!src.data || src.byte_len == 0)
        return false;
    if (src.row_stride > 0 && !src.field_offsets.empty()) {
        const std::size_t max_rows = src.byte_len / src.row_stride;
        const std::size_t shape_rows = (!src.shape.empty() && src.shape[0] > 0)
            ? static_cast<std::size_t>(src.shape[0])
            : max_rows;
        *out_rows = std::min(shape_rows, max_rows);
        *out_cols = src.field_offsets.size();
        return *out_rows > 0 && *out_cols > 0;
    }
    if (src.shape.size() == 2 && src.shape[0] > 0 && src.shape[1] > 0) {
        const std::size_t rows = static_cast<std::size_t>(src.shape[0]);
        const std::size_t cols = static_cast<std::size_t>(src.shape[1]);
        const std::size_t esz = caliper_ui::ui_raw_dtype_size(src.dtype);
        if (esz == 0)
            return false;
        const std::size_t stride = src.row_stride > 0 ? static_cast<std::size_t>(src.row_stride) : (cols * esz);
        if (stride < cols * esz)
            return false;
        const std::size_t max_rows = src.byte_len / stride;
        *out_rows = std::min(rows, max_rows);
        *out_cols = cols;
        return *out_rows > 0 && *out_cols > 0;
    }
    return false;
}

bool resolve_source_column(
    const caliper_ui::UiRawSource& src,
    const caliper_ui::UiColumnRef& ref,
    std::size_t ncols,
    std::size_t* out_idx) {
    if (!out_idx || ncols == 0)
        return false;
    if (ref.index_1based.has_value()) {
        const int idx = *ref.index_1based;
        if (idx < 1 || static_cast<std::size_t>(idx) > ncols)
            return false;
        *out_idx = static_cast<std::size_t>(idx - 1);
        return true;
    }
    if (!ref.name.empty()) {
        for (std::size_t i = 0; i < src.column_names.size() && i < ncols; ++i) {
            if (src.column_names[i] == ref.name) {
                *out_idx = i;
                return true;
            }
        }
        if (src.column_names.empty()) {
            if (ref.name == "x" && ncols >= 1) { *out_idx = 0; return true; }
            if (ref.name == "y" && ncols >= 2) { *out_idx = 1; return true; }
            if (ref.name == "z" && ncols >= 3) { *out_idx = 2; return true; }
        }
    }
    return false;
}

bool resolve_default_axis_column(
    const caliper_ui::UiRawSource& src,
    const caliper_ui::UiColumnRef& ref,
    std::size_t ncols,
    std::string_view default_name,
    std::size_t default_index_0based,
    std::size_t* out_idx) {
    if (ref.present())
        return resolve_source_column(src, ref, ncols, out_idx);
    if (!out_idx || ncols == 0)
        return false;
    for (std::size_t i = 0; i < src.column_names.size() && i < ncols; ++i) {
        if (src.column_names[i] == default_name) {
            *out_idx = i;
            return true;
        }
    }
    if (default_index_0based < ncols) {
        *out_idx = default_index_0based;
        return true;
    }
    return false;
}

caliper_ui::UiRawDType source_column_dtype(const caliper_ui::UiRawSource& src, std::size_t col_idx) {
    if (col_idx < src.field_dtypes.size())
        return src.field_dtypes[col_idx];
    return src.dtype;
}

double read_source_cell(
    const caliper_ui::UiRawSource& src,
    std::size_t row,
    std::size_t col,
    std::size_t ncols) {
    if (src.table_rows && src.table_rows->is_array()) {
        const nlohmann::json& r = (*src.table_rows)[row];
        if (!r.is_array() || col >= r.size())
            return std::numeric_limits<double>::quiet_NaN();
        return json_cell_number(r[col]);
    }
    if (!src.data)
        return std::numeric_limits<double>::quiet_NaN();
    if (src.row_stride > 0 && col < src.field_offsets.size()) {
        const caliper_ui::UiRawDType dt = source_column_dtype(src, col);
        const std::size_t esz = caliper_ui::ui_raw_dtype_size(dt);
        const std::size_t off = row * static_cast<std::size_t>(src.row_stride) + src.field_offsets[col];
        if (esz == 0 || off + esz > src.byte_len)
            return std::numeric_limits<double>::quiet_NaN();
        return caliper_ui::ui_raw_read_scalar(src.data + off, dt);
    }
    const std::size_t esz = caliper_ui::ui_raw_dtype_size(src.dtype);
    if (esz == 0)
        return std::numeric_limits<double>::quiet_NaN();
    const std::size_t off = src.row_stride > 0
        ? (row * static_cast<std::size_t>(src.row_stride) + col * esz)
        : ((row * ncols + col) * esz);
    if (off + esz > src.byte_len)
        return std::numeric_limits<double>::quiet_NaN();
    return caliper_ui::ui_raw_read_scalar(src.data + off, src.dtype);
}

std::uint32_t read_source_u32(
    const caliper_ui::UiRawSource& src,
    std::size_t row,
    std::size_t col,
    std::size_t ncols) {
    if (!src.data) {
        const double d = read_source_cell(src, row, col, ncols);
        return std::isfinite(d) ? static_cast<std::uint32_t>(std::max(0.0, d)) : 0u;
    }
    std::size_t off = 0;
    if (src.row_stride > 0 && col < src.field_offsets.size()) {
        off = row * static_cast<std::size_t>(src.row_stride) + src.field_offsets[col];
    } else if (src.row_stride > 0) {
        off = row * static_cast<std::size_t>(src.row_stride) + col * 4u;
    } else {
        off = (row * ncols + col) * 4u;
    }
    if (off + 4u > src.byte_len)
        return 0u;
    std::uint32_t v = 0;
    std::memcpy(&v, src.data + off, 4u);
    return v;
}

}  // namespace caliper_live_views
