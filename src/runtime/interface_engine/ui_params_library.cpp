// Each parameter read links the area to the key, even if the host has no value for it.
#include "runtime/interface_engine/ui_params_library.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include "lualib.h"

#include <cstddef>
#include <string>

namespace caliper_ui {
namespace {

int l_params_get(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    std::size_t len = 0;
    const char* name = luaL_checklstring(state, 1, &len);
    const std::string key(name, len);
    self->record_param_read(key);
    self->active_backend->area_link_read(UiLinkReadKind::param, key);
    const auto it = self->active_input->params.find(key);
    if (it == self->active_input->params.end()) {
        lua_pushnil(state);
        return 1;
    }
    lua_pushnumber(state, it->second);
    return 1;
}

}  // namespace

void register_params_library(lua_State* state) {
    static const luaL_Reg kParamsFuncs[] = {
        {"get", &l_params_get},
        {nullptr, nullptr},
    };
    register_table_funcs(state, "params", kParamsFuncs);
}

}  // namespace caliper_ui
