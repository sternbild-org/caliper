// Convert frame values to Luau tables and read pick keys from the Luau stack.
// The piece thread owns the stack. Invalid key arrays raise Luau errors. The VM owns the budget.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_pick_value.h"

#include "lua.h"
#include <nlohmann/json.hpp>

#include <vector>

namespace caliper_ui {

void push_json_value(lua_State* L, const nlohmann::json& v, int depth = 0, bool freeze = false);
void push_pick_key(lua_State* state, const UiPickKey& k);
bool parse_lua_pick_key(lua_State* state, int idx, UiPickKey* out, const char* err_ctx);
std::vector<UiPickKey> parse_lua_pick_keys_array(lua_State* state, int idx, const char* err_ctx);
void push_pick_data_table_ex(lua_State* state, const UiPickData& p, bool ensure_keys);
void push_pick_data_table(lua_State* state, const UiPickData& p);
void push_canvas_input_table(lua_State* state, const UiCanvasInput& inp, bool include_tex);
void push_scene_input_table(lua_State* state, const UiSceneInput& inp);
void push_canvas_local_pointer_table(lua_State* state, const UiCanvasLocalPointer& lp);

}  // namespace caliper_ui
