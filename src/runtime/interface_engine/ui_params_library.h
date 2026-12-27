// The params library gives a piece read access to its frame parameters.
// The VM thread owns the Luau state. A missing parameter yields nil. The host supplies the values.
#pragma once

#include "lua.h"

namespace caliper_ui {

void register_params_library(lua_State* state);

}  // namespace caliper_ui
