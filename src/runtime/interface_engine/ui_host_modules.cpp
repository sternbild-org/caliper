// Compiles the Luau host modules once and installs them as read-only globals of a piece VM.
//
// The text of a module does not belong in this file. It is a file in host_modules/, and
// luau_text.cmake embeds it. A new module needs that file, a constant in luau_text.cmake
// and ui_host_modules_internal.h, a row in the table below and its type in ui_defs.d.luau.
#include "runtime/interface_engine/ui_host_modules.h"

#include "runtime/interface_engine/ui_host_modules_internal.h"

#include "Luau/BytecodeBuilder.h"
#include "Luau/Compiler.h"
#include "lua.h"
#include "lualib.h"

#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace caliper_ui {
namespace {

void deep_freeze_table(lua_State* L, int idx, std::unordered_set<const void*>& seen) {
    const int abs_idx = lua_absindex(L, idx);
    if (!lua_istable(L, abs_idx))
        return;

    const void* ptr = lua_topointer(L, abs_idx);
    if (ptr != nullptr && !seen.insert(ptr).second)
        return;

    luaL_checkstack(L, 4, "deep_freeze_table");

    if (lua_getmetatable(L, abs_idx) != 0) {
        deep_freeze_table(L, -1, seen);
        lua_pop(L, 1);
    }

    lua_pushnil(L);
    while (lua_next(L, abs_idx) != 0) {
        if (lua_istable(L, -2))
            deep_freeze_table(L, -2, seen);
        if (lua_istable(L, -1))
            deep_freeze_table(L, -1, seen);
        lua_pop(L, 1);
    }

    lua_setreadonly(L, abs_idx, 1);
}

}  // namespace

const std::vector<UiHostModuleSource>& builtin_host_module_sources() {
    static const std::vector<UiHostModuleSource> kSources = {
        {"state_typed", kStateTypedSource},
        {"axis", kAxisSource},
        {"colorbar", kColorbarSource},
        {"legend", kLegendSource},
        {"class_bars", kClassBarsSource},
        {"tensor_view", kTensorViewSource},
    };
    return kSources;
}

const std::vector<UiHostModuleBytecode>& cached_host_modules() {
    static std::once_flag s_once;
    static std::vector<UiHostModuleBytecode> s_compiled;
    std::call_once(s_once, []() {
        const auto& sources = builtin_host_module_sources();
        s_compiled.reserve(sources.size());
        Luau::CompileOptions compile_opts;
        compile_opts.optimizationLevel = 1;
        compile_opts.debugLevel = 1;
        Luau::ParseOptions parse_opts;
        for (const UiHostModuleSource& src : sources) {
            Luau::BytecodeBuilder builder;
            Luau::compileOrThrow(builder, std::string(src.source), compile_opts, parse_opts);
            s_compiled.push_back(UiHostModuleBytecode{
                std::string(src.name),
                builder.getBytecode(),
            });
        }
    });
    return s_compiled;
}

void install_host_modules(lua_State* L) {
    for (const UiHostModuleBytecode& mod : cached_host_modules()) {
        const std::string chunk = "@" + mod.name + ".luau";
        if (luau_load(L, chunk.c_str(), mod.bytecode.data(), mod.bytecode.size(), 0) != 0)
            lua_error(L);
        lua_call(L, 0, 1);
        if (!lua_istable(L, -1))
            luaL_error(L, "host module '%s' must return a table", mod.name.c_str());
        std::unordered_set<const void*> seen;
        deep_freeze_table(L, -1, seen);
        lua_setglobal(L, mod.name.c_str());
    }
}

}  // namespace caliper_ui
