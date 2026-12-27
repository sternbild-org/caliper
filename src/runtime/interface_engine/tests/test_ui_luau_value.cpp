// Pick keys can contain zero bytes. The Luau representation must retain the full key.
#include "runtime/interface_engine/ui_luau_value.h"

#include "lualib.h"
#include <doctest/doctest.h>

#include <memory>
#include <string>

TEST_CASE("a string pick key keeps embedded zero bytes across the Luau stack") {
    std::unique_ptr<lua_State, decltype(&lua_close)> state(luaL_newstate(), lua_close);
    REQUIRE(state);
    const auto key = caliper_ui::UiPickKey::from_string(std::string("a\0b", 3));
    caliper_ui::push_pick_key(state.get(), key);
    caliper_ui::UiPickKey decoded;
    REQUIRE(caliper_ui::parse_lua_pick_key(state.get(), -1, &decoded, "pick"));
    CHECK(decoded == key);
}
