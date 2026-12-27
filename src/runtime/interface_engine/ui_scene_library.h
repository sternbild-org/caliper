// This module registers the scene functions for each piece.
// The piece thread owns the Luau state. Script errors return through Luau. The backend supplies the host data.
#pragma once

#include "lua.h"

namespace caliper_ui {

void register_scene_library(lua_State* L);

}  // namespace caliper_ui
