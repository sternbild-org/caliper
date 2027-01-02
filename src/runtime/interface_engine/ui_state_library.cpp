// A piece reads its own writes before the host receives the draw result.
#include "runtime/interface_engine/ui_state_library.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_luau_value.h"
#include "runtime/interface_engine/ui_vm_args.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include "lualib.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace caliper_ui {
namespace {

std::size_t json_native_bytes(const nlohmann::json& j) {
    std::size_t bytes = sizeof(nlohmann::json);
    if (j.is_string()) {
        bytes += j.get_ref<const std::string&>().size();
    } else if (j.is_array()) {
        for (const auto& e : j) bytes += json_native_bytes(e);
    } else if (j.is_object()) {
        for (auto it = j.begin(); it != j.end(); ++it) bytes += it.key().size() + json_native_bytes(it.value());
    }
    return bytes;
}

}  // namespace

void UiStateLibrary::clear() {
    state_writes.clear();
    state_reads.clear();
}

void UiStateLibrary::begin_frame(const nlohmann::json& input) {
    clear();
    working_states = input.is_object() ? input : nlohmann::json::object();
}

void UiStateLibrary::finish_frame(UiFrameResult& out) {
    out.state_writes = std::move(state_writes);
    out.state_reads = std::move(state_reads);
}

int UiStateLibrary::l_state_get(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    std::size_t len = 0;
    const char* id = luaL_checklstring(state, 1, &len);
    const std::string key(id, len);
    auto& values = self->states;
    if (values.state_reads.insert(key).second)
        self->guard.record_read(key);
    self->active_backend->area_link_read(UiLinkReadKind::state, key);
    if (values.working_states.is_object()) {
        auto it = values.working_states.find(key);
        if (it != values.working_states.end()) {
            push_json_value(state, *it);
            return 1;
        }
    }
    lua_pushnil(state);
    return 1;
}

int UiStateLibrary::l_state_set(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);

    std::size_t len = 0;
    const char* id = luaL_checklstring(state, 1, &len);
    const std::string key(id, len);

    nlohmann::json value;
    const int t = lua_type(state, 2);
    if (t == LUA_TBOOLEAN) {
        value = (lua_toboolean(state, 2) != 0);
    } else if (t == LUA_TNUMBER) {
        const double d = lua_tonumber(state, 2);
        if (!std::isfinite(d))
            luaL_error(state, "state value must be a finite number");
        value = d;
    } else if (t == LUA_TSTRING) {
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, 2, &slen);
        if (slen > limits::kInputTextBytesMax)
            input_text_too_long(state, "state string");
        value = std::string(s, slen);
    } else if (t == LUA_TTABLE) {
        const int n = lua_objlen(state, 2);
        if (static_cast<std::size_t>(std::max(n, 0)) > limits::kPlotPointsMax)
            luaL_error(state, "state array exceeds maximum length");
        nlohmann::json arr = nlohmann::json::array();
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(state, 2, i);
            const int et = lua_type(state, -1);
            if (et == LUA_TNUMBER) {
                const double d = lua_tonumber(state, -1);
                lua_pop(state, 1);
                if (!std::isfinite(d))
                    luaL_error(state, "state array elements must be finite numbers, strings, or booleans");
                arr.push_back(d);
            } else if (et == LUA_TSTRING) {
                std::size_t slen = 0;
                const char* s = lua_tolstring(state, -1, &slen);
                if (slen > limits::kInputTextBytesMax) {
                    lua_pop(state, 1);
                    input_text_too_long(state, "state array string");
                }
                arr.push_back(std::string(s, slen));
                lua_pop(state, 1);
            } else if (et == LUA_TBOOLEAN) {
                const bool b = (lua_toboolean(state, -1) != 0);
                lua_pop(state, 1);
                arr.push_back(b);
            } else {
                lua_pop(state, 1);
                luaL_error(state, "state array elements must be finite numbers, strings, or booleans");
            }
        }
        int total_keys = 0;
        lua_pushnil(state);
        while (lua_next(state, 2) != 0) {
            ++total_keys;
            lua_pop(state, 1);
            if (total_keys > n) {
                lua_pop(state, 1);
                luaL_error(state, "state table must be a contiguous array");
            }
        }
        value = std::move(arr);
    } else {
        luaL_error(state, "state value must be number, boolean, string, or scalar array");
    }

    self->guard.consume_command(state);

    auto& values = self->states;
    if (!values.working_states.is_object())
        values.working_states = nlohmann::json::object();
    if (!values.working_states.contains(key) || values.working_states[key] != value)
        self->active_backend->area_link_write();
    values.working_states[key] = value;
    // The value lives twice in native memory: in the working states and in the write for the host.
    self->guard.record_state_bytes(2 * json_native_bytes(value) + key.size());
    values.state_writes.push_back(UiStateWrite{key, std::move(value)});
    return 0;
}

void UiStateLibrary::register_library(lua_State* state) {
    static const luaL_Reg kStateFuncs[] = {
        {"get", &l_state_get},
        {"set", &l_state_set},
        {nullptr, nullptr},
    };
    register_table_funcs(state, "state", kStateFuncs);
}

}  // namespace caliper_ui
