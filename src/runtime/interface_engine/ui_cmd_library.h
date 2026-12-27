// The cmd library queues the commands of a piece. Invalid arguments raise Luau errors.
// The VM publishes the queue only after a successful draw.
#pragma once

#include "runtime/interface_engine/ui_frame.h"

#include "lua.h"

#include <vector>

namespace caliper_ui {

// The piece thread keeps the queue until the draw ends, across all its slices.
class UiCmdLibrary {
public:
    static void register_library(lua_State* state);
    void clear();
    void finish_frame(UiFrameResult& out);

private:
    static int l_cmd_run(lua_State* state);

    std::vector<UiCommandCall> pending_commands;
};

}  // namespace caliper_ui
