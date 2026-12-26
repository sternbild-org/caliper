// The state library gives a piece its current values and stages writes for the host.
// Invalid values raise Luau errors. Only the VM publishes the result of a successful draw.
#pragma once

#include "runtime/interface_engine/ui_frame.h"

#include "lua.h"
#include <nlohmann/json.hpp>

#include <set>
#include <string>
#include <vector>

namespace caliper_ui {

// The piece thread keeps the values and reads of a draw across all its slices.
class UiStateLibrary {
public:
    static void register_library(lua_State* state);
    void clear();
    void begin_frame(const nlohmann::json& input);
    void finish_frame(UiFrameResult& out);
    const std::vector<UiStateWrite>& writes() const { return state_writes; }

private:
    static int l_state_get(lua_State* state);
    static int l_state_set(lua_State* state);

    nlohmann::json working_states = nlohmann::json::object();
    std::vector<UiStateWrite> state_writes;
    std::set<std::string> state_reads;
};

}  // namespace caliper_ui
