// The read-only theme table resolves each token with the backend of the active frame.
#include "runtime/interface_engine/ui_theme_library.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_colormap.h"
#include "runtime/interface_engine/ui_vm_args.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include "lualib.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace caliper_ui {
namespace {

std::uint32_t clamp_u8(double v) {
    if (v <= 0.0)
        return 0u;
    if (v >= 255.0)
        return 255u;
    return static_cast<std::uint32_t>(std::llround(v));
}

int l_theme_colormap(lua_State* state) {
    std::size_t len = 0;
    const char* name = luaL_checklstring(state, 1, &len);
    const double t = luaL_checknumber(state, 2);

    UiVm::Impl* self = UiVm::Impl::from_state(state);
    std::uint32_t rgba = 0;
    const std::string_view name_sv(name, len);
    const bool ok = (self && self->active_backend)
        ? self->active_backend->theme_colormap(name_sv, t, &rgba)
        : evaluate_ui_colormap(name_sv, t, &rgba);
    if (!ok) {
        const std::string bad_name(name_sv);
        luaL_error(state, "unknown colormap '%s'. Valid names: %s", bad_name.c_str(), ui_colormap_names_text());
    }

    lua_pushnumber(state, static_cast<double>(rgba));
    return 1;
}

int l_theme_rgba(lua_State* state) {
    const double r = check_finite_number(state, 1, "rgba r");
    const double g = check_finite_number(state, 2, "rgba g");
    const double b = check_finite_number(state, 3, "rgba b");
    const double a = opt_finite_number(state, 4, 255.0, "rgba a");

    const std::uint32_t packed =
        clamp_u8(r) |
        (clamp_u8(g) << 8) |
        (clamp_u8(b) << 16) |
        (clamp_u8(a) << 24);
    lua_pushnumber(state, static_cast<double>(packed));
    return 1;
}

int l_theme_with_alpha(lua_State* state) {
    const std::uint32_t c = check_color_u32(state, 1);
    const double alpha = check_finite_number(state, 2, "alpha");
    const std::uint32_t a = clamp_u8(alpha);
    const std::uint32_t out = (c & 0x00ffffffu) | (a << 24);
    lua_pushnumber(state, static_cast<double>(out));
    return 1;
}

int l_theme_series_color(lua_State* state) {
    const double raw = check_finite_number(state, 1, "series_color index");
    std::size_t idx = 1;
    if (raw > 1.0) {
        const double fl = std::floor(raw);
        if (fl <= 5.0) {
            idx = static_cast<std::size_t>(fl);
        } else {
            double rem = std::fmod(fl - 6.0, 16.0);
            if (rem < 0.0) rem += 16.0;
            idx = 6u + static_cast<std::size_t>(rem);
        }
    }
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    const std::uint32_t col = (self && self->active_backend)
        ? self->active_backend->theme_series_color(idx)
        : evaluate_ui_series_color(idx);
    lua_pushnumber(state, static_cast<double>(col));
    return 1;
}

int l_theme_index(lua_State* state) {
    if (lua_type(state, 2) != LUA_TSTRING) {
        lua_pushnil(state);
        return 1;
    }

    std::size_t len = 0;
    const char* key_ptr = lua_tolstring(state, 2, &len);
    const std::string_view key(key_ptr, len);

    if (key == "colormap") {
        lua_pushvalue(state, lua_upvalueindex(1));
        return 1;
    }
    if (key == "rgba") {
        lua_pushvalue(state, lua_upvalueindex(2));
        return 1;
    }
    if (key == "with_alpha") {
        lua_pushvalue(state, lua_upvalueindex(3));
        return 1;
    }
    if (key == "series_color") {
        lua_pushvalue(state, lua_upvalueindex(4));
        return 1;
    }

    UiVm::Impl* self = UiVm::Impl::from_state(state);
    const UiThemeTokens tok =
        (self && self->active_backend) ? self->active_backend->theme_tokens() : UiThemeTokens{};

    if (key == "ground") { lua_pushnumber(state, static_cast<double>(tok.ground)); return 1; }
    if (key == "deep") { lua_pushnumber(state, static_cast<double>(tok.deep)); return 1; }
    if (key == "plate") { lua_pushnumber(state, static_cast<double>(tok.plate)); return 1; }
    if (key == "plate_hover") { lua_pushnumber(state, static_cast<double>(tok.plate_hover)); return 1; }
    if (key == "rule") { lua_pushnumber(state, static_cast<double>(tok.rule)); return 1; }
    if (key == "rule_faint") { lua_pushnumber(state, static_cast<double>(tok.rule_faint)); return 1; }
    if (key == "text") { lua_pushnumber(state, static_cast<double>(tok.text)); return 1; }
    if (key == "secondary") { lua_pushnumber(state, static_cast<double>(tok.secondary)); return 1; }
    if (key == "faint") { lua_pushnumber(state, static_cast<double>(tok.faint)); return 1; }
    if (key == "accent") { lua_pushnumber(state, static_cast<double>(tok.accent)); return 1; }
    if (key == "focus") { lua_pushnumber(state, static_cast<double>(tok.focus)); return 1; }
    if (key == "line") { lua_pushnumber(state, static_cast<double>(tok.line)); return 1; }
    if (key == "flat_point") { lua_pushnumber(state, static_cast<double>(tok.flat_point)); return 1; }
    if (key == "warning") { lua_pushnumber(state, static_cast<double>(tok.warning)); return 1; }
    if (key == "status_error") { lua_pushnumber(state, static_cast<double>(tok.status_error)); return 1; }
    if (key == "error_text") { lua_pushnumber(state, static_cast<double>(tok.error_text)); return 1; }
    if (key == "status_run") { lua_pushnumber(state, static_cast<double>(tok.status_run)); return 1; }
    if (key == "status_wait") { lua_pushnumber(state, static_cast<double>(tok.status_wait)); return 1; }

    if (key == "ui_size") { lua_pushnumber(state, static_cast<double>(tok.ui_size)); return 1; }
    if (key == "small_size") { lua_pushnumber(state, static_cast<double>(tok.small_size)); return 1; }
    if (key == "mono_size") { lua_pushnumber(state, static_cast<double>(tok.mono_size)); return 1; }
    if (key == "text_scale") { lua_pushnumber(state, static_cast<double>(tok.text_scale)); return 1; }
    if (key == "row_height") { lua_pushnumber(state, static_cast<double>(tok.row_height)); return 1; }
    if (key == "pad") { lua_pushnumber(state, static_cast<double>(tok.pad)); return 1; }
    if (key == "gap") { lua_pushnumber(state, static_cast<double>(tok.gap)); return 1; }
    if (key == "space_1") { lua_pushnumber(state, static_cast<double>(tok.space_1)); return 1; }
    if (key == "space_2") { lua_pushnumber(state, static_cast<double>(tok.space_2)); return 1; }
    if (key == "space_3") { lua_pushnumber(state, static_cast<double>(tok.space_3)); return 1; }
    if (key == "rule_width") { lua_pushnumber(state, static_cast<double>(tok.rule_width)); return 1; }

    lua_pushnil(state);
    return 1;
}

}  // namespace

void register_theme_library(lua_State* L) {
    lua_newtable(L);
    lua_newtable(L);
    lua_pushcfunction(L, &l_theme_colormap, "theme.colormap");
    lua_pushcfunction(L, &l_theme_rgba, "theme.rgba");
    lua_pushcfunction(L, &l_theme_with_alpha, "theme.with_alpha");
    lua_pushcfunction(L, &l_theme_series_color, "theme.series_color");
    lua_pushcclosure(L, &l_theme_index, "theme.__index", 4);
    lua_setfield(L, -2, "__index");
    lua_pushstring(L, "locked");
    lua_setfield(L, -2, "__metatable");
    lua_setreadonly(L, -1, 1);
    lua_setmetatable(L, -2);
    lua_setreadonly(L, -1, 1);
    lua_setglobal(L, "theme");
}

}  // namespace caliper_ui
