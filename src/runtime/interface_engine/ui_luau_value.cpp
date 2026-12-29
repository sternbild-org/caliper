// Frame values use one-based array indices on the Luau stack.
#include "runtime/interface_engine/ui_luau_value.h"

#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include "lualib.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace caliper_ui {
namespace {

constexpr int kMaxJsonNestingDepth = 32;
constexpr std::size_t kPickKeysMax = 4096;

void push_canvas_input_fields(
    lua_State* state,
    const UiCanvasInput& inp,
    bool include_canvas_extras = false) {
    auto push_buttons = [&](const UiMouseButtons& b) {
        lua_createtable(state, 0, 3);
        lua_pushboolean(state, b.left ? 1 : 0);
        lua_setfield(state, -2, "left");
        lua_pushboolean(state, b.right ? 1 : 0);
        lua_setfield(state, -2, "right");
        lua_pushboolean(state, b.middle ? 1 : 0);
        lua_setfield(state, -2, "middle");
        lua_setreadonly(state, -1, 1);
    };

    lua_pushboolean(state, inp.hovered ? 1 : 0);
    lua_setfield(state, -2, "hovered");
    lua_pushboolean(state, inp.active ? 1 : 0);
    lua_setfield(state, -2, "active");
    lua_pushnumber(state, static_cast<double>(inp.x));
    lua_setfield(state, -2, "x");
    lua_pushnumber(state, static_cast<double>(inp.y));
    lua_setfield(state, -2, "y");
    lua_pushnumber(state, static_cast<double>(inp.dx));
    lua_setfield(state, -2, "dx");
    lua_pushnumber(state, static_cast<double>(inp.dy));
    lua_setfield(state, -2, "dy");
    if (include_canvas_extras) {
        lua_pushnumber(state, static_cast<double>(inp.origin_x));
        lua_setfield(state, -2, "origin_x");
        lua_pushnumber(state, static_cast<double>(inp.origin_y));
        lua_setfield(state, -2, "origin_y");
    }
    lua_pushnumber(state, static_cast<double>(inp.drag_x));
    lua_setfield(state, -2, "drag_x");
    lua_pushnumber(state, static_cast<double>(inp.drag_y));
    lua_setfield(state, -2, "drag_y");
    lua_pushnumber(state, static_cast<double>(inp.wheel));
    lua_setfield(state, -2, "wheel");
    lua_pushnumber(state, static_cast<double>(inp.wheel_x));
    lua_setfield(state, -2, "wheel_x");

    lua_pushboolean(state, inp.down.left ? 1 : 0);
    lua_setfield(state, -2, "down");
    if (include_canvas_extras) {
        lua_pushboolean(state, inp.pressed.left ? 1 : 0);
        lua_setfield(state, -2, "pressed");
        lua_pushboolean(state, inp.dragging ? 1 : 0);
        lua_setfield(state, -2, "dragging");
    }
    lua_pushboolean(state, inp.clicked.left ? 1 : 0);
    lua_setfield(state, -2, "clicked");
    lua_pushboolean(state, inp.double_clicked.left ? 1 : 0);
    lua_setfield(state, -2, "double_clicked");
    lua_pushboolean(state, inp.released.left ? 1 : 0);
    lua_setfield(state, -2, "released");

    push_buttons(inp.down);
    lua_setfield(state, -2, "buttons_down");
    if (include_canvas_extras) {
        push_buttons(inp.pressed);
        lua_setfield(state, -2, "buttons_pressed");
    }
    push_buttons(inp.clicked);
    lua_setfield(state, -2, "buttons_clicked");
    push_buttons(inp.double_clicked);
    lua_setfield(state, -2, "buttons_double_clicked");
    push_buttons(inp.released);
    lua_setfield(state, -2, "buttons_released");

    lua_createtable(state, 0, 4);
    lua_pushboolean(state, inp.mods.ctrl ? 1 : 0);
    lua_setfield(state, -2, "ctrl");
    lua_pushboolean(state, inp.mods.shift ? 1 : 0);
    lua_setfield(state, -2, "shift");
    lua_pushboolean(state, inp.mods.alt ? 1 : 0);
    lua_setfield(state, -2, "alt");
    lua_pushboolean(state, inp.mods.super ? 1 : 0);
    lua_setfield(state, -2, "super");
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "mods");
}

}  // namespace

void push_json_value(lua_State* L, const nlohmann::json& v, int depth, bool freeze) {
    if (depth > kMaxJsonNestingDepth || v.is_null()) {
        lua_pushnil(L);
        return;
    }
    if (v.is_boolean()) {
        lua_pushboolean(L, v.get<bool>() ? 1 : 0);
        return;
    }
    if (v.is_number_integer()) {
        lua_pushnumber(L, static_cast<double>(v.get<std::int64_t>()));
        return;
    }
    if (v.is_number_unsigned()) {
        lua_pushnumber(L, static_cast<double>(v.get<std::uint64_t>()));
        return;
    }
    if (v.is_number_float()) {
        lua_pushnumber(L, v.get<double>());
        return;
    }
    if (v.is_string()) {
        const std::string& s = v.get_ref<const std::string&>();
        lua_pushlstring(L, s.data(), s.size());
        return;
    }
    if (v.is_array()) {
        const int n = static_cast<int>(std::min<std::size_t>(v.size(), 65536));
        lua_createtable(L, n, 0);
        for (int i = 0; i < n; ++i) {
            push_json_value(L, v[static_cast<std::size_t>(i)], depth + 1, freeze);
            lua_rawseti(L, -2, i + 1);
        }
        if (freeze)
            lua_setreadonly(L, -1, 1);
        return;
    }
    if (v.is_object()) {
        lua_createtable(L, 0, static_cast<int>(std::min<std::size_t>(v.size(), 1024)));
        for (auto it = v.begin(); it != v.end(); ++it) {
            lua_pushlstring(L, it.key().data(), it.key().size());
            push_json_value(L, it.value(), depth + 1, freeze);
            lua_rawset(L, -3);
        }
        if (freeze)
            lua_setreadonly(L, -1, 1);
        return;
    }
    lua_pushnil(L);
}

void push_pick_key(lua_State* state, const UiPickKey& k) {
    switch (k.kind) {
        case UiPickKey::Kind::Int:
            lua_pushnumber(state, static_cast<double>(k.int_value));
            break;
        case UiPickKey::Kind::Number:
            lua_pushnumber(state, k.num_value);
            break;
        case UiPickKey::Kind::String:
            lua_pushlstring(state, k.str_value.data(), k.str_value.size());
            break;
        case UiPickKey::Kind::None:
        default:
            lua_pushnil(state);
            break;
    }
}

bool parse_lua_pick_key(lua_State* state, int idx, UiPickKey* out, const char* /*err_ctx*/) {
    if (!out)
        return false;
    const int abs_idx = lua_absindex(state, idx);
    const int t = lua_type(state, abs_idx);
    if (t == LUA_TNUMBER) {
        const double d = lua_tonumber(state, abs_idx);
        if (!std::isfinite(d))
            return false;
        *out = UiPickKey::from_double(d);
        return true;
    }
    if (t == LUA_TSTRING) {
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, abs_idx, &slen);
        if (slen == 0 || slen > limits::kInputTextBytesMax)
            return false;
        *out = UiPickKey::from_string(std::string(s, slen));
        return true;
    }
    return false;
}

std::vector<UiPickKey> parse_lua_pick_keys_array(lua_State* state, int idx, const char* err_ctx) {
    const int abs_idx = lua_absindex(state, idx);
    if (lua_type(state, abs_idx) != LUA_TTABLE)
        luaL_error(state, "%s field 'keys' must be an array of numbers or strings", err_ctx);
    const std::size_t len = static_cast<std::size_t>(std::max(0, lua_objlen(state, abs_idx)));
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->guard.consume_elements(state, len, "pick keys");
    if (len > kPickKeysMax)
        self->guard.fail(state, std::string(err_ctx) + " field 'keys' exceeds maximum of " +
            std::to_string(kPickKeysMax) + " entries");
    std::vector<UiPickKey> out;
    out.reserve(len);
    for (std::size_t i = 0; i < len; ++i) {
        lua_rawgeti(state, abs_idx, static_cast<int>(i) + 1);
        UiPickKey pk;
        const bool ok = parse_lua_pick_key(state, -1, &pk, err_ctx);
        lua_pop(state, 1);
        if (!ok) {
            luaL_error(
                state,
                "%s field 'keys' element %zu must be a finite number or non-empty string",
                err_ctx,
                i + 1);
        }
        out.push_back(std::move(pk));
    }
    return out;
}

void push_pick_data_table_ex(lua_State* state, const UiPickData& p, bool ensure_keys) {
    lua_createtable(state, 0, 19);
    if (p.key.has_value() && !p.key->empty()) {
        push_pick_key(state, *p.key);
        lua_setfield(state, -2, "key");
    } else if (p.index.has_value()) {
        lua_pushnumber(state, static_cast<double>(*p.index));
        lua_setfield(state, -2, "key");
    }
    if (!p.keys.empty()) {
        lua_createtable(state, static_cast<int>(p.keys.size()), 0);
        for (std::size_t i = 0; i < p.keys.size(); ++i) {
            push_pick_key(state, p.keys[i]);
            lua_rawseti(state, -2, static_cast<int>(i) + 1);
        }
        lua_setreadonly(state, -1, 1);
        lua_setfield(state, -2, "keys");
    } else if (ensure_keys) {
        if (p.key.has_value() && !p.key->empty()) {
            lua_createtable(state, 1, 0);
            push_pick_key(state, *p.key);
            lua_rawseti(state, -2, 1);
            lua_setreadonly(state, -1, 1);
            lua_setfield(state, -2, "keys");
        } else if (p.index.has_value()) {
            lua_createtable(state, 1, 0);
            lua_pushnumber(state, static_cast<double>(*p.index));
            lua_rawseti(state, -2, 1);
            lua_setreadonly(state, -1, 1);
            lua_setfield(state, -2, "keys");
        }
    }
    if (p.panel.has_value() && !p.panel->empty()) {
        lua_pushlstring(state, p.panel->data(), p.panel->size());
        lua_setfield(state, -2, "panel");
    }
    lua_pushnumber(state, static_cast<double>(p.version));
    lua_setfield(state, -2, "version");
    if (p.entity.has_value()) {
        lua_pushlstring(state, p.entity->data(), p.entity->size());
        lua_setfield(state, -2, "entity");
    }
    if (p.space.has_value() && !p.space->empty()) {
        lua_pushlstring(state, p.space->data(), p.space->size());
        lua_setfield(state, -2, "space");
    } else {
        lua_pushliteral(state, "default");
        lua_setfield(state, -2, "space");
    }
    if (p.index.has_value()) {
        lua_pushnumber(state, static_cast<double>(*p.index));
        lua_setfield(state, -2, "index");
    }
    if (p.row_id.has_value()) {
        lua_pushnumber(state, static_cast<double>(*p.row_id));
        lua_setfield(state, -2, "row_id");
    }
    if (p.row.has_value()) {
        lua_pushnumber(state, static_cast<double>(*p.row));
        lua_setfield(state, -2, "row");
    }
    if (p.column.has_value()) {
        lua_pushnumber(state, static_cast<double>(*p.column));
        lua_setfield(state, -2, "column");
    }
    if (p.x.has_value()) {
        lua_pushnumber(state, *p.x);
        lua_setfield(state, -2, "x");
    }
    if (p.y.has_value()) {
        lua_pushnumber(state, *p.y);
        lua_setfield(state, -2, "y");
    }
    if (p.z.has_value()) {
        lua_pushnumber(state, *p.z);
        lua_setfield(state, -2, "z");
    }
    if (p.value.has_value()) {
        lua_pushnumber(state, *p.value);
        lua_setfield(state, -2, "value");
    }
    if (p.step.has_value()) {
        lua_pushnumber(state, static_cast<double>(*p.step));
        lua_setfield(state, -2, "step");
    }
    if (p.annotation.has_value()) {
        lua_pushlstring(state, p.annotation->data(), p.annotation->size());
        lua_setfield(state, -2, "annotation");
    }
    if (p.program.has_value()) {
        lua_pushlstring(state, p.program->data(), p.program->size());
        lua_setfield(state, -2, "program");
    }
    if (p.item.has_value()) {
        lua_pushnumber(state, static_cast<double>(*p.item));
        lua_setfield(state, -2, "item");
    }
    if (!p.fields.empty()) {
        lua_createtable(state, 0, static_cast<int>(p.fields.size()));
        for (const auto& kv : p.fields) {
            lua_pushlstring(state, kv.first.data(), kv.first.size());
            lua_pushnumber(state, kv.second);
            lua_rawset(state, -3);
        }
        lua_setreadonly(state, -1, 1);
        lua_setfield(state, -2, "fields");
    }
    lua_setreadonly(state, -1, 1);
}

void push_pick_data_table(lua_State* state, const UiPickData& p) {
    push_pick_data_table_ex(state, p, /*ensure_keys=*/false);
}

void push_canvas_input_table(lua_State* state, const UiCanvasInput& inp, bool include_tex) {
    lua_createtable(state, 0, include_tex ? 25 : 25);
    push_canvas_input_fields(state, inp, /*include_canvas_extras=*/!include_tex);

    if (!include_tex) {
        if (!inp.hit.empty())
            lua_pushlstring(state, inp.hit.data(), inp.hit.size());
        else
            lua_pushnil(state);
        lua_setfield(state, -2, "hit");
    }

    if (include_tex) {
        if (inp.tex_x.has_value())
            lua_pushnumber(state, static_cast<double>(*inp.tex_x));
        else
            lua_pushnil(state);
        lua_setfield(state, -2, "tex_x");

        if (inp.tex_y.has_value())
            lua_pushnumber(state, static_cast<double>(*inp.tex_y));
        else
            lua_pushnil(state);
        lua_setfield(state, -2, "tex_y");

        if (inp.texel_index.has_value())
            lua_pushnumber(state, static_cast<double>(*inp.texel_index));
        else
            lua_pushnil(state);
        lua_setfield(state, -2, "index");

        if (inp.space.has_value())
            lua_pushlstring(state, inp.space->data(), inp.space->size());
        else
            lua_pushnil(state);
        lua_setfield(state, -2, "space");

        if (inp.pick.has_value())
            push_pick_data_table(state, *inp.pick);
        else
            lua_pushnil(state);
        lua_setfield(state, -2, "pick");

        if (inp.hover_pick.has_value())
            push_pick_data_table(state, *inp.hover_pick);
        else
            lua_pushnil(state);
        lua_setfield(state, -2, "hover_pick");
    }

    lua_setreadonly(state, -1, 1);
}

void push_scene_input_table(lua_State* state, const UiSceneInput& inp) {
    lua_createtable(state, 0, 21);
    push_canvas_input_fields(state, inp.canvas, /*include_canvas_extras=*/false);

    if (inp.pick.has_value())
        push_pick_data_table(state, *inp.pick);
    else
        lua_pushnil(state);
    lua_setfield(state, -2, "pick");

    if (inp.hover_pick.has_value())
        push_pick_data_table(state, *inp.hover_pick);
    else
        lua_pushnil(state);
    lua_setfield(state, -2, "hover_pick");

    lua_setreadonly(state, -1, 1);
}

void push_canvas_local_pointer_table(lua_State* state, const UiCanvasLocalPointer& lp) {
    lua_createtable(state, 0, 17);
    lua_pushboolean(state, lp.hovered ? 1 : 0);
    lua_setfield(state, -2, "hovered");
    lua_pushboolean(state, lp.active ? 1 : 0);
    lua_setfield(state, -2, "active");
    lua_pushnumber(state, static_cast<double>(lp.x));
    lua_setfield(state, -2, "x");
    lua_pushnumber(state, static_cast<double>(lp.y));
    lua_setfield(state, -2, "y");
    lua_pushnumber(state, static_cast<double>(lp.dx));
    lua_setfield(state, -2, "dx");
    lua_pushnumber(state, static_cast<double>(lp.dy));
    lua_setfield(state, -2, "dy");
    lua_pushnumber(state, static_cast<double>(lp.origin_x));
    lua_setfield(state, -2, "origin_x");
    lua_pushnumber(state, static_cast<double>(lp.origin_y));
    lua_setfield(state, -2, "origin_y");
    lua_pushnumber(state, static_cast<double>(lp.drag_x));
    lua_setfield(state, -2, "drag_x");
    lua_pushnumber(state, static_cast<double>(lp.drag_y));
    lua_setfield(state, -2, "drag_y");
    lua_pushboolean(state, lp.down ? 1 : 0);
    lua_setfield(state, -2, "down");
    lua_pushboolean(state, lp.pressed ? 1 : 0);
    lua_setfield(state, -2, "pressed");
    lua_pushboolean(state, lp.dragging ? 1 : 0);
    lua_setfield(state, -2, "dragging");
    lua_pushboolean(state, lp.released ? 1 : 0);
    lua_setfield(state, -2, "released");
    lua_pushboolean(state, lp.clicked ? 1 : 0);
    lua_setfield(state, -2, "clicked");
    if (lp.clip_bottom) {
        lua_pushnumber(state, *lp.clip_bottom);
        lua_setfield(state, -2, "clip_bottom");
    }
    lua_pushboolean(state, lp.double_clicked ? 1 : 0);
    lua_setfield(state, -2, "double_clicked");
    lua_setreadonly(state, -1, 1);
}

}  // namespace caliper_ui
