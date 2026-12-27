// The picks library reads key spaces and sends selections and hover changes to UiPickWrites.
// The piece thread calls this library. Invalid arguments and budget errors raise Luau errors.
#pragma once

#include "lua.h"

namespace caliper_ui {

void register_picks_library(lua_State* state);

}  // namespace caliper_ui
