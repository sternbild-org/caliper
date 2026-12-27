// The ui library exposes widgets and layout callbacks to a piece.
// The piece thread owns the Luau state. Script errors return through Luau. The backend supplies the host data.
#pragma once

#include "lua.h"

namespace caliper_ui {

void register_ui_module(lua_State* L);

}  // namespace caliper_ui
