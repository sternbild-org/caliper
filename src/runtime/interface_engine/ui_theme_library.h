// The theme library exposes the host palette and color functions to a piece.
// The piece thread owns the Luau state. Script errors return through Luau. The backend supplies the host data.
#pragma once

#include "lua.h"

namespace caliper_ui {

void register_theme_library(lua_State* L);

}  // namespace caliper_ui
