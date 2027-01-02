// These checks convert script arguments on the piece thread.
// The VM owns the Luau state and receives errors. Each library checks its own options.
#pragma once

#include "lua.h"

#include <cstdint>

namespace caliper_ui {

inline constexpr char kNumberElementFormat[] = "%s element %d must be a number";
inline constexpr char kFiniteNumberElementFormat[] = "%s element %d must be a finite number";

void input_text_too_long(lua_State* state, const char* what);
const char* input_key_range(lua_State* state, const char* name, const char* field);
int check_positive_dimension(lua_State* state, double value, const char* function, const char* field);
void read_shape_dimensions(lua_State* state, int shape, int count, int* dims,
                           const char* function, const char* field);
double check_finite_number(lua_State* state, int idx, const char* what);
double opt_finite_number(lua_State* state, int idx, double def, const char* what);
bool is_finite_float_double(double v);
float check_finite_float(lua_State* state, int idx, const char* what);
float opt_finite_float(lua_State* state, int idx, float def, const char* what);
std::uint32_t double_to_color_u32(double d);
std::uint32_t check_color_u32(lua_State* state, int idx);

}  // namespace caliper_ui
