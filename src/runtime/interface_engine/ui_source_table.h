// The source table reader resolves column references and reads cells from a borrowed source.
// The piece thread owns the Luau stack and the caller keeps the data alive.
// Invalid references in a script raise a Luau error. A missing column returns false.
// The plot and scene libraries decide how to draw the values.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_raw_source.h"

#include "lua.h"

#include <cstddef>

namespace caliper_ui {

int check_column_index(lua_State* state, double value, const char* key, const char* fn_name, int max_index);
UiColumnRef parse_optional_column_ref(lua_State* state, int tbl, const char* key, const char* fn_name);
bool read_source_plot_table_dims(const UiRawSource& src, std::size_t* out_rows, std::size_t* out_cols, bool allow_1d);
bool resolve_plot_source_col(const UiRawSource& src, const UiColumnRef& ref, std::size_t ncols, std::size_t* out_idx);
double read_plot_source_cell(const UiRawSource& src, std::size_t row, std::size_t col, std::size_t ncols);

}  // namespace caliper_ui
