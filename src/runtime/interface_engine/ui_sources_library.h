// The sources library exposes frame data to Luau and records reads and diagnostics.
// The piece thread calls this library. Invalid arguments and budget errors raise Luau errors.
#pragma once

#include "lua.h"

namespace caliper_ui {

void register_sources_library(lua_State* state);

}  // namespace caliper_ui
