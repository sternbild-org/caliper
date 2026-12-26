// The first-party Luau modules that each piece reads as globals, such as axis and
// legend. The Luau text of the modules is in host_modules/.
//
// The sources and the bytecode belong to the process and never change after their
// first use, thus each thread can read them. An error in a module is a fault of the
// build. The compile step throws it, and the install step raises it as a Luau error.
#pragma once

#include <string>
#include <string_view>
#include <vector>

struct lua_State;

namespace caliper_ui {

struct UiHostModuleSource {
    std::string_view name;
    std::string_view source;
};

struct UiHostModuleBytecode {
    std::string name;
    std::string bytecode;
};

// Returns the ordered embedded Luau sources for all first-party host-loaded
// furniture modules (loaded before luaL_sandbox on every UiVm).
const std::vector<UiHostModuleSource>& builtin_host_module_sources();

// Compiles all embedded host modules once via std::call_once and returns
// immutable bytecode blobs in dependency order.
const std::vector<UiHostModuleBytecode>& cached_host_modules();

// Loads, executes, recursively deep-freezes, and binds all host modules onto
// main Luau state L before luaL_sandbox(L). Must run inside a protected call.
void install_host_modules(lua_State* L);

}  // namespace caliper_ui
