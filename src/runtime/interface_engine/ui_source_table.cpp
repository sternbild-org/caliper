// A plot or scene can use named fields, dense arrays or JSON rows.
#include "runtime/interface_engine/ui_source_table.h"

#include "runtime/interface_engine/ui_limits.h"

#include "lualib.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace caliper_ui {

int check_column_index(lua_State* state, double value, const char* key, const char* fn_name, int max_index) {
    if (!std::isfinite(value) || std::floor(value) != value || value < 1.0 || value > max_index)
        luaL_error(state, "%s '%s' column index must be an integer in 1..%d", fn_name, key, max_index);
    return static_cast<int>(value);
}

UiColumnRef parse_optional_column_ref(
    lua_State* state,
    int tbl,
    const char* key,
    const char* fn_name) {
    UiColumnRef out;
    lua_pushstring(state, key);
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        const int t = lua_type(state, -1);
        if (t == LUA_TNUMBER) {
            const double d = lua_tonumber(state, -1);
            lua_pop(state, 1);
            out.index_1based = check_column_index(state, d, key, fn_name, limits::kTableColumnsMax);
            return out;
        }
        if (t == LUA_TSTRING) {
            std::size_t slen = 0;
            const char* s = lua_tolstring(state, -1, &slen);
            if (slen == 0 || slen > 256) {
                lua_pop(state, 1);
                luaL_error(state, "%s '%s' column name must be 1..256 bytes", fn_name, key);
            }
            out.name.assign(s, slen);
            lua_pop(state, 1);
            return out;
        }
        lua_pop(state, 1);
        luaL_error(state, "%s '%s' must be a column name or 1-based column index", fn_name, key);
    }
    lua_pop(state, 1);
    return out;
}

bool read_source_plot_table_dims(const UiRawSource& src, std::size_t* out_rows, std::size_t* out_cols, bool allow_1d) {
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
        const std::size_t esz = ui_raw_dtype_size(src.dtype);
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
    if (allow_1d && src.shape.size() == 1 && src.shape[0] > 0) {
        const std::size_t rows = static_cast<std::size_t>(src.shape[0]);
        const std::size_t esz = ui_raw_dtype_size(src.dtype);
        if (esz == 0)
            return false;
        const std::size_t max_rows = src.byte_len / esz;
        *out_rows = std::min(rows, max_rows);
        *out_cols = 1;
        return *out_rows > 0;
    }
    return false;
}

bool resolve_plot_source_col(
    const UiRawSource& src,
    const UiColumnRef& ref,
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
        }
    }
    return false;
}

double read_plot_source_cell(const UiRawSource& src, std::size_t row, std::size_t col, std::size_t ncols) {
    if (src.table_rows && src.table_rows->is_array()) {
        const nlohmann::json& r = (*src.table_rows)[row];
        if (!r.is_array() || col >= r.size())
            return std::numeric_limits<double>::quiet_NaN();
        const nlohmann::json& c = r[col];
        if (c.is_number())
            return c.get<double>();
        if (c.is_boolean())
            return c.get<bool>() ? 1.0 : 0.0;
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (!src.data)
        return std::numeric_limits<double>::quiet_NaN();
    if (src.row_stride > 0 && col < src.field_offsets.size()) {
        const UiRawDType dt = col < src.field_dtypes.size() ? src.field_dtypes[col] : src.dtype;
        const std::size_t esz = ui_raw_dtype_size(dt);
        const std::size_t off = row * static_cast<std::size_t>(src.row_stride) + src.field_offsets[col];
        if (esz == 0 || off + esz > src.byte_len)
            return std::numeric_limits<double>::quiet_NaN();
        return ui_raw_read_scalar(src.data + off, dt);
    }
    const std::size_t esz = ui_raw_dtype_size(src.dtype);
    if (esz == 0)
        return std::numeric_limits<double>::quiet_NaN();
    const std::size_t off = src.row_stride > 0
        ? (row * static_cast<std::size_t>(src.row_stride) + col * esz)
        : ((row * ncols + col) * esz);
    if (off + esz > src.byte_len)
        return std::numeric_limits<double>::quiet_NaN();
    return ui_raw_read_scalar(src.data + off, src.dtype);
}

}  // namespace caliper_ui
