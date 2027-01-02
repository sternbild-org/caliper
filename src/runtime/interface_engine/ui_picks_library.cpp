// The current frame supplies the backend mask or the selection for the same key space.
#include "runtime/interface_engine/ui_picks_library.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_luau_value.h"
#include "runtime/interface_engine/ui_pick_value.h"
#include "runtime/interface_engine/ui_pick_writes.h"
#include "runtime/interface_engine/ui_vm_args.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include "lualib.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace caliper_ui {
namespace {

constexpr std::size_t kPickAnnotationMaxBytes = 256;
constexpr std::size_t kPickFieldsMaxKeys = 32;
constexpr std::size_t kPickFieldKeyMaxBytes = 64;

bool parse_pick_target_arg(
    lua_State* state,
    UiVm::Impl* self,
    const char* fn_name,
    bool* out_clear,
    std::string* out_space,
    UiPickData* out_pick) {
    *out_clear = false;
    out_space->clear();
    *out_pick = UiPickData{};

    if (lua_isnoneornil(state, 1)) {
        *out_clear = true;
        return true;
    }

    const int t = lua_type(state, 1);
    if (t == LUA_TNUMBER) {
        const double n = lua_tonumber(state, 1);
        if (!std::isfinite(n))
            luaL_error(state, "%s number must be finite", fn_name);
        *out_space = "default";
        out_pick->entity = self->active_input->panel_id;
        out_pick->panel = self->active_input->panel_id;
        out_pick->space = *out_space;
        out_pick->key = UiPickKey::from_double(n);
        out_pick->value = n;
        if (out_pick->key->is_int())
            out_pick->index = out_pick->key->int_value;
        normalize_ui_pick_data(*out_pick, *out_space);
        return true;
    }

    if (t == LUA_TSTRING) {
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, 1, &slen);
        if (slen == 0 || slen > limits::kInputTextBytesMax)
            luaL_error(state, "%s", input_key_range(state, fn_name, "string key"));
        *out_space = "default";
        out_pick->entity = self->active_input->panel_id;
        out_pick->panel = self->active_input->panel_id;
        out_pick->space = *out_space;
        out_pick->key = UiPickKey::from_string(std::string(s, slen));
        normalize_ui_pick_data(*out_pick, *out_space);
        return true;
    }

    if (t != LUA_TTABLE)
        luaL_error(state, "%s target must be nil, a finite number, a string, or a table", fn_name);

    const int tbl = lua_absindex(state, 1);

    std::string explicit_space;
    lua_pushstring(state, "space");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TSTRING) {
            lua_pop(state, 1);
            luaL_error(state, "%s field 'space' must be a string", fn_name);
        }
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, -1, &slen);
        if (slen > limits::kInputTextBytesMax) {
            lua_pop(state, 1);
            input_text_too_long(state, lua_pushfstring(state, "%s field 'space'", fn_name));
        }
        explicit_space = self->resolve_key_space(std::string_view(s, slen), "");
    }
    lua_pop(state, 1);

    lua_pushstring(state, "clear");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TBOOLEAN) {
            lua_pop(state, 1);
            luaL_error(state, "%s field 'clear' must be a boolean", fn_name);
        }
        const bool do_clear = lua_toboolean(state, -1) != 0;
        lua_pop(state, 1);
        if (do_clear) {
            *out_clear = true;
            *out_space = explicit_space;
            return true;
        }
    } else {
        lua_pop(state, 1);
    }

    *out_space = explicit_space.empty() ? std::string("default") : explicit_space;
    out_pick->space = *out_space;
    out_pick->panel = self->active_input->panel_id;
    out_pick->entity = (*out_space != "default") ? *out_space : self->active_input->panel_id;

    lua_pushstring(state, "entity");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TSTRING) {
            lua_pop(state, 1);
            luaL_error(state, "%s field 'entity' must be a string", fn_name);
        }
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, -1, &slen);
        if (slen > limits::kInputTextBytesMax) {
            lua_pop(state, 1);
            input_text_too_long(state, lua_pushfstring(state, "%s field 'entity'", fn_name));
        }
        out_pick->entity = std::string(s, slen);
    }
    lua_pop(state, 1);

    lua_pushstring(state, "key");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        UiPickKey pk;
        if (!parse_lua_pick_key(state, -1, &pk, fn_name)) {
            lua_pop(state, 1);
            luaL_error(state, "%s field 'key' must be a finite number or non-empty string", fn_name);
        }
        out_pick->key = std::move(pk);
    }
    lua_pop(state, 1);

    lua_pushstring(state, "keys");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        out_pick->keys = parse_lua_pick_keys_array(state, -1, fn_name);
    }
    lua_pop(state, 1);

    auto read_opt_int = [&](const char* key, std::optional<std::int64_t>& target) {
        lua_pushstring(state, key);
        lua_rawget(state, tbl);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TNUMBER) {
                lua_pop(state, 1);
                luaL_error(state, "%s field '%s' must be an integer", fn_name, key);
            }
            const double d = lua_tonumber(state, -1);
            lua_pop(state, 1);
            if (!std::isfinite(d) || std::floor(d) != d || std::fabs(d) > limits::kMaxSafeInt)
                luaL_error(state, "%s field '%s' must be a finite integer", fn_name, key);
            target = static_cast<std::int64_t>(d);
            return;
        }
        lua_pop(state, 1);
    };

    auto read_opt_num = [&](const char* key, std::optional<double>& target) {
        lua_pushstring(state, key);
        lua_rawget(state, tbl);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TNUMBER) {
                lua_pop(state, 1);
                luaL_error(state, "%s field '%s' must be a finite number", fn_name, key);
            }
            const double d = lua_tonumber(state, -1);
            lua_pop(state, 1);
            if (!std::isfinite(d))
                luaL_error(state, "%s field '%s' must be a finite number", fn_name, key);
            target = d;
            return;
        }
        lua_pop(state, 1);
    };

    read_opt_int("index", out_pick->index);
    read_opt_int("row_id", out_pick->row_id);
    read_opt_int("row", out_pick->row);
    read_opt_int("column", out_pick->column);
    read_opt_num("x", out_pick->x);
    read_opt_num("y", out_pick->y);
    read_opt_num("z", out_pick->z);
    read_opt_num("value", out_pick->value);
    read_opt_int("step", out_pick->step);

    lua_pushstring(state, "annotation");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TSTRING) {
            lua_pop(state, 1);
            luaL_error(state, "%s field 'annotation' must be a string", fn_name);
        }
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, -1, &slen);
        if (slen > kPickAnnotationMaxBytes) {
            lua_pop(state, 1);
            luaL_error(state, "%s field 'annotation' exceeds %zu bytes", fn_name, kPickAnnotationMaxBytes);
        }
        out_pick->annotation = std::string(s, slen);
    }
    lua_pop(state, 1);

    lua_pushstring(state, "fields");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TTABLE) {
            lua_pop(state, 1);
            luaL_error(state, "%s field 'fields' must be a table", fn_name);
        }
        const int ftbl = lua_absindex(state, -1);
        lua_pushnil(state);
        while (lua_next(state, ftbl) != 0) {
            if (lua_type(state, -2) != LUA_TSTRING) {
                lua_pop(state, 3);
                luaL_error(state, "%s 'fields' keys must be strings", fn_name);
            }
            std::size_t klen = 0;
            const char* k = lua_tolstring(state, -2, &klen);
            if (klen == 0 || klen > kPickFieldKeyMaxBytes) {
                lua_pop(state, 3);
                luaL_error(state, "%s 'fields' key must be 1..%zu bytes", fn_name, kPickFieldKeyMaxBytes);
            }
            if (lua_type(state, -1) != LUA_TNUMBER) {
                lua_pop(state, 3);
                luaL_error(state, "%s 'fields' values must be finite numbers", fn_name);
            }
            const double v = lua_tonumber(state, -1);
            if (!std::isfinite(v)) {
                lua_pop(state, 3);
                luaL_error(state, "%s 'fields' values must be finite numbers", fn_name);
            }
            if (out_pick->fields.size() >= kPickFieldsMaxKeys) {
                lua_pop(state, 3);
                luaL_error(state, "%s 'fields' exceeds maximum of %zu keys", fn_name, kPickFieldsMaxKeys);
            }
            out_pick->fields[std::string(k, klen)] = v;
            lua_pop(state, 1);
        }
    }
    lua_pop(state, 1);

    normalize_ui_pick_data(*out_pick, *out_space);
    return true;
}

int l_picks_selection(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    if (lua_isnoneornil(state, 1)) {
        self->record_key_space_read({});
        self->active_backend->area_link_read(UiLinkReadKind::selection);
    }

    if (!lua_isnoneornil(state, 1)) {
        if (lua_type(state, 1) != LUA_TSTRING)
            luaL_error(state, "picks.selection space_or_panel must be a string or nil");
        std::size_t len = 0;
        const char* p = lua_tolstring(state, 1, &len);
        const std::string raw(p, len);
        const std::string resolved = self->resolve_key_space(raw, raw);
        self->record_key_space_read(resolved);
        if (resolved != raw) self->record_key_space_read(raw);
        self->active_backend->area_link_read(UiLinkReadKind::selection, resolved);

        if (const auto it = self->picks.key_spaces().find(resolved); it != self->picks.key_spaces().end()) {
            if (it->second.selection.has_value()) {
                push_pick_data_table_ex(state, *it->second.selection, /*ensure_keys=*/true);
                return 1;
            }
            lua_pushnil(state);
            return 1;
        }
        if (resolved != raw) {
            if (const auto it = self->picks.key_spaces().find(raw); it != self->picks.key_spaces().end()) {
                if (it->second.selection.has_value()) {
                    push_pick_data_table_ex(state, *it->second.selection, /*ensure_keys=*/true);
                    return 1;
                }
                lua_pushnil(state);
                return 1;
            }
        }
        if (self->picks.all_selections_cleared() ||
            self->picks.selection_cleared(resolved) ||
            self->picks.selection_cleared(raw)) {
            lua_pushnil(state);
            return 1;
        }
        // Lookup by panel ID across key spaces (latest selection emitted by that panel).
        const UiPickData* by_panel = nullptr;
        std::uint64_t best_seq = 0;
        for (const auto& [sp, snap] : self->picks.key_spaces()) {
            (void)sp;
            if (snap.selection.has_value() && snap.selection->panel == raw) {
                if (!by_panel || snap.selection_seq >= best_seq) {
                    by_panel = &*snap.selection;
                    best_seq = snap.selection_seq;
                }
            }
        }
        if (by_panel) {
            push_pick_data_table_ex(state, *by_panel, /*ensure_keys=*/true);
            return 1;
        }
        // Fallback to legacy per-panel selection map when that selection's space is not managed/cleared.
        if (self->picks.panel_selections().is_object()) {
            const auto it = self->picks.panel_selections().find(raw);
            if (it != self->picks.panel_selections().end() && it->is_object()) {
                UiPickData pk = ui_pick_data_from_json(*it);
                if (!pk.panel.has_value())
                    pk.panel = raw;
                const std::string leg_space = (pk.space.has_value() && !pk.space->empty())
                    ? self->resolve_key_space(*pk.space, *pk.space)
                    : std::string("default");
                if (self->picks.key_spaces().count(leg_space) == 0 &&
                    !self->picks.selection_cleared(leg_space) &&
                    (!pk.space.has_value() ||
                     (self->picks.key_spaces().count(*pk.space) == 0 &&
                      !self->picks.selection_cleared(*pk.space)))) {
                    normalize_ui_pick_data(pk, "default");
                    push_pick_data_table_ex(state, pk, /*ensure_keys=*/true);
                    return 1;
                }
            }
        }
        lua_pushnil(state);
        return 1;
    }

    // Argument is nil: return latest active selection across key spaces, else legacy current panel.
    const UiPickData* latest = nullptr;
    std::uint64_t best_seq = 0;
    for (const auto& [sp, snap] : self->picks.key_spaces()) {
        (void)sp;
        if (snap.selection.has_value()) {
            if (!latest || snap.selection_seq >= best_seq) {
                latest = &*snap.selection;
                best_seq = snap.selection_seq;
            }
        }
    }
    if (latest) {
        push_pick_data_table_ex(state, *latest, /*ensure_keys=*/true);
        return 1;
    }
    if (!self->picks.all_selections_cleared() && self->picks.panel_selections().is_object()) {
        const auto it = self->picks.panel_selections().find(self->active_input->panel_id);
        if (it != self->picks.panel_selections().end() && it->is_object()) {
            UiPickData pk = ui_pick_data_from_json(*it);
            if (!pk.panel.has_value())
                pk.panel = self->active_input->panel_id;
            const std::string leg_space = (pk.space.has_value() && !pk.space->empty())
                ? self->resolve_key_space(*pk.space, *pk.space)
                : std::string("default");
            if (self->picks.key_spaces().count(leg_space) == 0 &&
                !self->picks.selection_cleared(leg_space) &&
                (!pk.space.has_value() ||
                 (self->picks.key_spaces().count(*pk.space) == 0 &&
                  !self->picks.selection_cleared(*pk.space)))) {
                normalize_ui_pick_data(pk, "default");
                push_pick_data_table_ex(state, pk, /*ensure_keys=*/true);
                return 1;
            }
        }
    }
    lua_pushnil(state);
    return 1;
}

int l_picks_hovered(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    if (lua_isnoneornil(state, 1)) self->active_backend->area_link_read(UiLinkReadKind::hover);

    if (!lua_isnoneornil(state, 1)) {
        if (lua_type(state, 1) != LUA_TSTRING)
            luaL_error(state, "picks.hovered space_or_panel must be a string or nil");
        std::size_t len = 0;
        const char* p = lua_tolstring(state, 1, &len);
        const std::string raw(p, len);
        const std::string resolved = self->resolve_key_space(raw, raw);
        self->active_backend->area_link_read(UiLinkReadKind::hover, resolved);

        if (const auto it = self->picks.key_spaces().find(resolved); it != self->picks.key_spaces().end()) {
            if (it->second.hovered.has_value()) {
                push_pick_data_table_ex(state, *it->second.hovered, /*ensure_keys=*/false);
                return 1;
            }
            lua_pushnil(state);
            return 1;
        }
        if (resolved != raw) {
            if (const auto it = self->picks.key_spaces().find(raw); it != self->picks.key_spaces().end()) {
                if (it->second.hovered.has_value()) {
                    push_pick_data_table_ex(state, *it->second.hovered, /*ensure_keys=*/false);
                    return 1;
                }
                lua_pushnil(state);
                return 1;
            }
        }
        if (self->picks.all_hovers_cleared() ||
            self->picks.hover_cleared(resolved) ||
            self->picks.hover_cleared(raw)) {
            lua_pushnil(state);
            return 1;
        }
        const UiPickData* by_panel = nullptr;
        std::uint64_t best_seq = 0;
        for (const auto& [sp, snap] : self->picks.key_spaces()) {
            (void)sp;
            if (snap.hovered.has_value() && snap.hovered->panel == raw) {
                if (!by_panel || snap.hover_seq >= best_seq) {
                    by_panel = &*snap.hovered;
                    best_seq = snap.hover_seq;
                }
            }
        }
        if (by_panel) {
            push_pick_data_table_ex(state, *by_panel, /*ensure_keys=*/false);
            return 1;
        }
        if (self->picks.legacy_hovered().is_object()) {
            UiPickData pk = ui_pick_data_from_json(self->picks.legacy_hovered());
            const std::string leg_space = (pk.space.has_value() && !pk.space->empty())
                ? self->resolve_key_space(*pk.space, *pk.space)
                : std::string("default");
            if (self->picks.key_spaces().count(leg_space) == 0 &&
                !self->picks.hover_cleared(leg_space) &&
                (!pk.space.has_value() ||
                 (self->picks.key_spaces().count(*pk.space) == 0 &&
                  !self->picks.hover_cleared(*pk.space)))) {
                normalize_ui_pick_data(pk, "default");
                if (pk.space == resolved || pk.space == raw || pk.panel == raw || pk.entity == raw ||
                    raw == self->active_input->panel_id) {
                    push_pick_data_table_ex(state, pk, /*ensure_keys=*/false);
                    return 1;
                }
            }
        }
        lua_pushnil(state);
        return 1;
    }

    const UiPickData* latest = nullptr;
    std::uint64_t best_seq = 0;
    for (const auto& [sp, snap] : self->picks.key_spaces()) {
        (void)sp;
        if (snap.hovered.has_value()) {
            if (!latest || snap.hover_seq >= best_seq) {
                latest = &*snap.hovered;
                best_seq = snap.hover_seq;
            }
        }
    }
    if (latest) {
        push_pick_data_table_ex(state, *latest, /*ensure_keys=*/false);
        return 1;
    }
    if (!self->picks.all_hovers_cleared() && self->picks.legacy_hovered().is_object()) {
        UiPickData pk = ui_pick_data_from_json(self->picks.legacy_hovered());
        const std::string leg_space = (pk.space.has_value() && !pk.space->empty())
            ? self->resolve_key_space(*pk.space, *pk.space)
            : std::string("default");
        if (self->picks.key_spaces().count(leg_space) == 0 &&
            !self->picks.hover_cleared(leg_space) &&
            (!pk.space.has_value() ||
             (self->picks.key_spaces().count(*pk.space) == 0 &&
              !self->picks.hover_cleared(*pk.space)))) {
            normalize_ui_pick_data(pk, "default");
            push_pick_data_table_ex(state, pk, /*ensure_keys=*/false);
            return 1;
        }
    }
    lua_pushnil(state);
    return 1;
}

int l_picks_select(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);

    bool do_clear = false;
    std::string space;
    UiPickData pick;
    parse_pick_target_arg(state, self, "picks.select", &do_clear, &space, &pick);

    if (do_clear) {
        self->picks.apply_pick(self->active_input, self->active_backend, UiPickWrite{true, nlohmann::json::object(), space});
        return 0;
    }
    if (pick.key.has_value() && pick.keys.empty())
        pick.keys.push_back(*pick.key);
    self->picks.apply_pick(self->active_input, self->active_backend, UiPickWrite{false, ui_pick_data_to_json(pick), space});
    return 0;
}

int l_picks_hover(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);

    bool do_clear = false;
    std::string space;
    UiPickData pick;
    parse_pick_target_arg(state, self, "picks.hover", &do_clear, &space, &pick);

    if (do_clear) {
        self->picks.apply_hover(self->active_input, self->active_backend, UiHoverWrite{true, space, std::nullopt, /*explicit_write=*/true});
        return 0;
    }
    self->picks.apply_hover(self->active_input, self->active_backend, UiHoverWrite{false, space, std::move(pick), /*explicit_write=*/true});
    return 0;
}

std::shared_ptr<const caliper_pick::MaskSnapshot> read_mask(lua_State* state, int argument) {
    auto* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    std::string space;
    if (!lua_isnoneornil(state, argument)) {
        if (lua_type(state, argument) != LUA_TSTRING) luaL_error(state, "pick space must be a string or nil");
        std::size_t size = 0;
        const char* raw = lua_tolstring(state, argument, &size);
        space = self->resolve_key_space(std::string_view(raw, size), std::string_view(raw, size));
    }
    self->record_key_space_read(space);
    if (self->active_backend) {
        self->active_backend->area_link_read(UiLinkReadKind::selection, space);
        if (auto snapshot = self->active_backend->key_mask_snapshot(space)) return snapshot;
    }
    const UiKeySpaceSnapshot* selected = nullptr;
    if (!space.empty()) {
        const auto it = self->picks.key_spaces().find(space);
        if (it != self->picks.key_spaces().end()) selected = &it->second;
    } else {
        for (const auto& [name, snapshot] : self->picks.key_spaces())
            if (!selected || snapshot.selection_seq > selected->selection_seq) selected = &snapshot;
    }
    if (!selected) return {};
    if (selected->mask) return selected->mask;
    std::uint32_t capacity = 0;
    const auto measure = [&](const UiPickKey& key) {
        const auto value = key.as_int();
        if (value && *value >= 0 && *value < caliper_pick::kMaskKeysMax)
            capacity = std::max(capacity, std::uint32_t(*value) + 1);
    };
    if (selected->selection) {
        if (selected->selection->key) measure(*selected->selection->key);
        for (const auto& key : selected->selection->keys) measure(key);
    }
    self->guard.consume_mask_bytes(state, ((capacity + 31u) / 32u) * 4u);
    auto mask = std::make_shared<caliper_pick::MaskSnapshot>();
    mask->version = selected->version;
    const auto add = [&](const UiPickKey& key) {
        const auto value = key.as_int();
        if (!value || *value < 0 || *value >= caliper_pick::kMaskKeysMax) return;
        const auto k = std::uint32_t(*value), word = k >> 5u, bit = 1u << (k & 31u);
        mask->capacity = std::max(mask->capacity, k + 1);
        if (mask->bits.size() <= word) mask->bits.resize(word + 1);
        if (!(mask->bits[word] & bit)) { mask->bits[word] |= bit; ++mask->count; }
    };
    if (selected->selection) {
        if (selected->selection->key) add(*selected->selection->key);
        for (const auto& key : selected->selection->keys) add(key);
    }
    return mask;
}

int l_picks_count(lua_State* state) {
    const auto mask = read_mask(state, 1);
    lua_pushnumber(state, mask ? mask->count : 0);
    lua_pushnumber(state, mask ? double(mask->version) : 0);
    return 2;
}

int l_picks_mask(lua_State* state) {
    const auto mask = read_mask(state, 1);
    if (mask) {
        const auto bytes = (mask->capacity + 7u) / 8u;
        auto* self = UiVm::Impl::from_state(state);
        self->guard.consume_mask_bytes(state, bytes);
        auto* buffer = static_cast<std::uint8_t*>(lua_newbuffer(state, bytes));
        for (std::size_t i = 0; i < bytes; ++i)
            buffer[i] = i / 4 < mask->bits.size() ? std::uint8_t(mask->bits[i / 4] >> ((i & 3u) * 8u)) : 0;
    } else lua_pushnil(state);
    lua_pushnumber(state, mask ? double(mask->version) : 0);
    return 2;
}

int l_picks_is_selected(lua_State* state) {
    const auto mask = read_mask(state, 2);
    bool selected = false;
    if (lua_type(state, 1) == LUA_TNUMBER) {
        const auto value = lua_tonumber(state, 1);
        selected = mask && std::isfinite(value) && value >= 0 && value < caliper_pick::kMaskKeysMax &&
                   std::floor(value) == value && mask->selected(std::uint32_t(value));
    } else if (lua_type(state, 1) == LUA_TSTRING) {
        auto* self = UiVm::Impl::from_state(state);
        std::size_t size = 0;
        const char* raw = lua_tolstring(state, 1, &size);
        const auto key = UiPickKey::from_string(std::string(raw, size));
        std::string space = lua_isnoneornil(state, 2) ? "" : lua_tostring(state, 2);
        space = self->resolve_key_space(space, space);
        for (const auto& [name, snapshot] : self->picks.key_spaces())
            if (space.empty() || name == space) selected = selected || snapshot.is_key_selected(key);
    } else luaL_error(state, "picks.is_selected key must be a number or string");
    lua_pushboolean(state, selected);
    return 1;
}

int l_picks_version(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    if (lua_isnoneornil(state, 1)) {
        self->record_key_space_read({});
        self->active_backend->area_link_read(UiLinkReadKind::selection);
        self->active_backend->area_link_read(UiLinkReadKind::hover);
    }

    if (!lua_isnoneornil(state, 1)) {
        if (lua_type(state, 1) != LUA_TSTRING)
            luaL_error(state, "picks.version space must be a string or nil");
        std::size_t len = 0;
        const char* s = lua_tolstring(state, 1, &len);
        const std::string raw(s, len);
        const std::string resolved = self->resolve_key_space(raw, raw);
        self->record_key_space_read(resolved);
        if (resolved != raw) self->record_key_space_read(raw);
        self->active_backend->area_link_read(UiLinkReadKind::selection, resolved);
        self->active_backend->area_link_read(UiLinkReadKind::hover, resolved);

        if (const auto it = self->picks.key_spaces().find(resolved); it != self->picks.key_spaces().end()) {
            lua_pushnumber(state, static_cast<double>(it->second.version));
            return 1;
        }
        if (resolved != raw) {
            if (const auto it = self->picks.key_spaces().find(raw); it != self->picks.key_spaces().end()) {
                lua_pushnumber(state, static_cast<double>(it->second.version));
                return 1;
            }
        }
        lua_pushnumber(state, 0.0);
        return 1;
    }

    lua_pushnumber(state, static_cast<double>(self->picks.version()));
    return 1;
}

}  // namespace

void register_picks_library(lua_State* state) {
    static const luaL_Reg kPicksFuncs[] = {
        {"selection", &l_picks_selection},
        {"hovered", &l_picks_hovered},
        {"select", &l_picks_select},
        {"hover", &l_picks_hover},
        {"version", &l_picks_version},
        {"count", &l_picks_count},
        {"mask", &l_picks_mask},
        {"is_selected", &l_picks_is_selected},
        {nullptr, nullptr},
    };
    register_table_funcs(state, "picks", kPicksFuncs);
}

}  // namespace caliper_ui
