#include "runtime/interface_engine/ui_scene_library.h"

#include "runtime/interface_engine/ui_canvas_path.h"
#include "runtime/interface_engine/ui_colormap.h"
#include "runtime/interface_engine/ui_draw_scope.h"
#include "runtime/interface_engine/ui_frame_guard.h"
#include "runtime/interface_engine/ui_luau_value.h"
#include "runtime/interface_engine/ui_pick_writes.h"
#include "runtime/interface_engine/ui_source_table.h"
#include "runtime/interface_engine/ui_vm_args.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace caliper_ui {

namespace {

void require_scene_open(lua_State* state, UiVm::Impl* self, const char* fn_name) {
    self->require_frame(state);
    if (!self->draw.scene_open())
        luaL_error(state, "scene.%s may only be called between scene.begin and scene.finish", fn_name);
}

void read_finite_float_array(
    lua_State* state,
    int tbl_idx,
    std::size_t count,
    std::vector<float>& out,
    const char* what) {
    out.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        lua_rawgeti(state, tbl_idx, static_cast<int>(i) + 1);
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v)) {
            if (isnum && !std::isfinite(v)) {
                if (UiVm::Impl* self = UiVm::Impl::from_state(state))
                    self->record_nan_source(what);
            }
            luaL_error(state, "%s element %d must be a finite number", what, static_cast<int>(i) + 1);
        }
        out[i] = static_cast<float>(v);
    }
}

void read_finite_nonneg_float_array(
    lua_State* state,
    int tbl_idx,
    std::size_t count,
    std::vector<float>& out,
    const char* what) {
    out.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        lua_rawgeti(state, tbl_idx, static_cast<int>(i) + 1);
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v) || v < 0.0) {
            if (isnum && !std::isfinite(v)) {
                if (UiVm::Impl* self = UiVm::Impl::from_state(state))
                    self->record_nan_source(what);
            }
            luaL_error(state, "%s element %d must be a finite non-negative number", what, static_cast<int>(i) + 1);
        }
        out[i] = static_cast<float>(v);
    }
}

void read_color_u32_array(
    lua_State* state,
    int tbl_idx,
    std::size_t count,
    std::vector<std::uint32_t>& out,
    const char* what) {
    out.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        lua_rawgeti(state, tbl_idx, static_cast<int>(i) + 1);
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v))
            luaL_error(state, "%s element %d must be a finite number", what, static_cast<int>(i) + 1);
        out[i] = double_to_color_u32(v);
    }
}

UiSceneOpts parse_scene_opts(lua_State* state, int idx) {
    UiSceneOpts opts;
    if (lua_isnoneornil(state, idx))
        return opts;
    luaL_checktype(state, idx, LUA_TTABLE);
    const int tbl = lua_absindex(state, idx);

    auto read_opt_string = [&](const char* key, std::string& target) {
        lua_pushstring(state, key);
        lua_rawget(state, tbl);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TSTRING) {
                lua_pop(state, 1);
                luaL_error(state, "scene.begin option '%s' must be a string", key);
            }
            std::size_t slen = 0;
            const char* s = lua_tolstring(state, -1, &slen);
            if (slen > limits::kInputTextBytesMax) {
                lua_pop(state, 1);
                luaL_error(state, "scene.begin option '%s' exceeds maximum length", key);
            }
            target.assign(s, slen);
        }
        lua_pop(state, 1);
    };

    auto read_opt_bool = [&](const char* key, std::optional<bool>& target) {
        lua_pushstring(state, key);
        lua_rawget(state, tbl);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TBOOLEAN) {
                lua_pop(state, 1);
                luaL_error(state, "scene.begin option '%s' must be a boolean", key);
            }
            target = (lua_toboolean(state, -1) != 0);
        }
        lua_pop(state, 1);
    };

    auto read_opt_double = [&](const char* key, std::optional<double>& target, bool require_positive) {
        lua_pushstring(state, key);
        lua_rawget(state, tbl);
        if (!lua_isnil(state, -1)) {
            int isnum = 0;
            const double v = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum || !std::isfinite(v) || (require_positive && v <= 0.0)) {
                luaL_error(
                    state,
                    require_positive
                        ? "scene.begin option '%s' must be a finite positive number"
                        : "scene.begin option '%s' must be a finite number",
                    key);
            }
            target = v;
            return;
        }
        lua_pop(state, 1);
    };

    read_opt_string("camera", opts.camera);
    if (!opts.camera.empty() && opts.camera != "pan_zoom" && opts.camera != "orbit")
        luaL_error(state, "scene.begin option 'camera' must be 'pan_zoom' or 'orbit'");

    read_opt_bool("interactive", opts.interactive);
    read_opt_bool("y_down", opts.y_down);
    read_opt_double("center_x", opts.center_x, false);
    read_opt_double("center_y", opts.center_y, false);
    read_opt_double("half_height", opts.half_height, true);

    std::optional<bool> lock_view;
    read_opt_bool("lock_view", lock_view);
    if (lock_view.has_value())
        opts.lock_view = *lock_view;

    lua_pushstring(state, "target");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "scene.begin option 'target' must be a 3-element array");
        }
        const int t_idx = lua_absindex(state, -1);
        if (lua_objlen(state, t_idx) != 3) {
            lua_pop(state, 1);
            luaL_error(state, "scene.begin option 'target' must contain exactly 3 finite numbers");
        }
        std::array<double, 3> target{};
        for (int i = 0; i < 3; ++i) {
            lua_rawgeti(state, t_idx, i + 1);
            int isnum = 0;
            const double v = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum || !std::isfinite(v)) {
                lua_pop(state, 1);
                luaL_error(state, "scene.begin option 'target' elements must be finite numbers");
            }
            target[static_cast<std::size_t>(i)] = v;
        }
        opts.target = target;
    }
    lua_pop(state, 1);

    read_opt_double("distance", opts.distance, true);
    read_opt_double("azimuth", opts.azimuth, false);
    read_opt_double("elevation", opts.elevation, false);

    read_opt_string("up", opts.up);
    if (!opts.up.empty() && opts.up != "y" && opts.up != "z")
        luaL_error(state, "scene.begin option 'up' must be 'y' or 'z'");

    read_opt_bool("axes", opts.axes);
    read_opt_bool("labels", opts.labels);
    read_opt_bool("scale_bar", opts.scale_bar);
    read_opt_string("program", opts.program);
    read_opt_string("key_space", opts.key_space);
    read_opt_string("panel", opts.panel);
    read_opt_string("live_scene", opts.live_scene);
    std::optional<bool> delegate_opt;
    read_opt_bool("delegate", delegate_opt);
    if (delegate_opt.has_value())
        opts.delegate = *delegate_opt;
    return opts;
}

int l_scene_begin(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->before_ui_or_plot_call(state);
    if (self->draw.scene_open())
        luaL_error(state, "nested scene.begin is not allowed");
    if (self->draw.plot_open())
        luaL_error(state, "scene.begin cannot be called inside plot.begin");

    std::size_t id_len = 0;
    const char* id_raw = luaL_checklstring(state, 1, &id_len);
    if (id_len > limits::kInputTextBytesMax)
        luaL_error(state, "scene.begin id exceeds maximum length");
    const float w = static_cast<float>(check_finite_number(state, 2, "scene width"));
    const float h = static_cast<float>(check_finite_number(state, 3, "scene height"));
    UiSceneOpts opts = parse_scene_opts(state, 4);
    if (!opts.key_space.empty()) opts.key_space = self->resolve_key_space(opts.key_space, opts.key_space);

    self->guard.consume_widget(state);
    self->guard.consume_scene_view(state);

    const std::string scene_hit_key = "scene:" + std::string(id_raw, id_len);
    self->active_backend->set_next_scene_suppress_left_drag(
        self->gestures.scope_suppresses_navigation(scene_hit_key));

    const bool opened = self->active_backend->scene_begin(std::string_view(id_raw, id_len), w, h, opts);
    if (opened) {
        self->draw.begin(UiDrawScope::Surface::Scene, scene_hit_key, self->gestures);
        self->path.reset();
    }
    lua_pushboolean(state, opened ? 1 : 0);
    return 1;
}

void read_scene_mark_fields(
    lua_State* state,
    UiVm::Impl* self,
    int tbl,
    const char* fn_name,
    std::optional<UiPickKey>& key_out,
    std::vector<UiPickKey>* keys_out,
    std::string& key_space_out,
    bool& auto_highlight_out,
    bool& selectable_out,
    std::string_view default_space) {
    lua_pushstring(state, "key");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        const std::string ctx = std::string(fn_name) + " 'key'";
        UiPickKey pk;
        if (!parse_lua_pick_key(state, -1, &pk, ctx.c_str())) {
            lua_pop(state, 1);
            luaL_error(state, "%s must be a finite number or non-empty string", ctx.c_str());
        }
        key_out = std::move(pk);
    }
    lua_pop(state, 1);

    if (keys_out) {
        lua_pushstring(state, "keys");
        lua_rawget(state, tbl);
        if (!lua_isnil(state, -1)) {
            const std::string ctx = std::string(fn_name) + " 'keys'";
            *keys_out = parse_lua_pick_keys_array(state, -1, ctx.c_str());
        }
        lua_pop(state, 1);
    }

    lua_pushstring(state, "key_space");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TSTRING) {
            lua_pop(state, 1);
            luaL_error(state, "%s 'key_space' must be a string", fn_name);
        }
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, -1, &slen);
        key_space_out.assign(s, slen);
    }
    lua_pop(state, 1);

    lua_pushstring(state, "auto_highlight");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TBOOLEAN) {
            lua_pop(state, 1);
            luaL_error(state, "%s 'auto_highlight' must be a boolean", fn_name);
        }
        auto_highlight_out = (lua_toboolean(state, -1) != 0);
    }
    lua_pop(state, 1);

    lua_pushstring(state, "selectable");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TBOOLEAN) {
            lua_pop(state, 1);
            luaL_error(state, "%s 'selectable' must be a boolean", fn_name);
        }
        selectable_out = (lua_toboolean(state, -1) != 0);
    }
    lua_pop(state, 1);

    const bool has_keys = (keys_out != nullptr && !keys_out->empty());
    if (!default_space.empty()) {
        key_space_out = self ? self->resolve_key_space(key_space_out, default_space)
                             : (key_space_out.empty() ? std::string(default_space) : key_space_out);
    } else if (!key_space_out.empty() || key_out.has_value() || has_keys) {
        key_space_out = self ? self->resolve_key_space(key_space_out, "default")
                             : (key_space_out.empty() ? std::string("default") : key_space_out);
    }
    if (self && self->active_backend && auto_highlight_out && !key_space_out.empty()) {
        self->active_backend->area_link_read(UiLinkReadKind::hover, key_space_out);
        self->active_backend->area_link_read(UiLinkReadKind::selection, key_space_out);
    }
}

std::int64_t validate_scene_source_rows_and_cols(
    lua_State* state,
    const UiRawSource& raw,
    const UiColumnRef& x,
    const UiColumnRef& y,
    const UiColumnRef& z,
    const UiColumnRef& color_col,
    const UiColumnRef& size_col,
    const char* fn_name) {
    std::int64_t rows = 0;
    std::int64_t cols = 0;
    if (raw.table_rows != nullptr) {
        rows = static_cast<std::int64_t>(raw.table_rows->size());
        cols = static_cast<std::int64_t>(raw.column_names.size());
        if (cols == 0 && rows > 0 && (*raw.table_rows)[0].is_array())
            cols = static_cast<std::int64_t>((*raw.table_rows)[0].size());
    } else if (raw.row_stride > 0) {
        rows = raw.shape.empty() ? 0 : raw.shape[0];
        cols = !raw.field_offsets.empty()
            ? static_cast<std::int64_t>(raw.field_offsets.size())
            : static_cast<std::int64_t>(raw.row_stride / 4u);
    } else {
        if (raw.shape.size() != 2)
            luaL_error(state, "%s source tensor must be 2-D (N, C)", fn_name);
        rows = raw.shape[0];
        cols = raw.shape[1];
        if (rows < 0 || cols < 2)
            luaL_error(state, "%s source tensor must have shape (N, C) with C >= 2", fn_name);
        const std::uint64_t need =
            static_cast<std::uint64_t>(rows) * static_cast<std::uint64_t>(cols) * ui_raw_dtype_size(raw.dtype);
        if (rows > 0 && (!raw.data || raw.byte_len < need))
            luaL_error(state, "%s source tensor buffer is shorter than its declared shape", fn_name);
    }

    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->guard.check_scene_points(state, static_cast<std::uint64_t>(std::max<std::int64_t>(0, rows)));
    if (rows == 0)
        return 0;

    auto check_col = [&](const UiColumnRef& ref, const char* field_label) {
        if (!ref.present())
            return;
        if (ref.index_1based.has_value()) {
            if (*ref.index_1based < 1 || *ref.index_1based > cols) {
                luaL_error(
                    state,
                    "%s '%s' column index %d is out of range 1..%lld",
                    fn_name,
                    field_label,
                    *ref.index_1based,
                    static_cast<long long>(cols));
            }
            return;
        }
        for (const std::string& nm : raw.column_names) {
            if (nm == ref.name)
                return;
        }
        if (raw.column_names.empty()) {
            if ((ref.name == "x" && cols >= 1) ||
                (ref.name == "y" && cols >= 2) ||
                (ref.name == "z" && cols >= 3))
                return;
        }
        luaL_error(state, "%s '%s' column '%s' not found in source", fn_name, field_label, ref.name.c_str());
    };

    check_col(x, "x");
    check_col(y, "y");
    check_col(z, "z");
    check_col(color_col, "color_col");
    check_col(size_col, "size_col");
    return rows;
}

template <typename Source>
bool draw_scene_source(lua_State* state, UiVm::Impl* self, int tbl, std::string_view id, const char* fn_name) {
    constexpr bool points = std::is_same_v<Source, UiSceneSourcePoints>;
    lua_pushstring(state, "source");
    lua_rawget(state, tbl);
    if (lua_isnil(state, -1)) {
        lua_pop(state, 1);
        return false;
    }
    if (lua_type(state, -1) != LUA_TSTRING) {
        lua_pop(state, 1);
        luaL_error(state, "%s 'source' must be a string", fn_name);
    }
    std::size_t src_len = 0;
    const char* src_raw = lua_tolstring(state, -1, &src_len);
    const std::string slot(src_raw, src_len);
    lua_pop(state, 1);
    if (slot.empty() || slot.size() > 256)
        luaL_error(state, "%s 'source' must be 1..256 bytes", fn_name);

    lua_pushstring(state, "xs");
    lua_rawget(state, tbl);
    const bool has_xs = !lua_isnil(state, -1);
    lua_pop(state, 1);
    lua_pushstring(state, "ys");
    lua_rawget(state, tbl);
    const bool has_ys = !lua_isnil(state, -1);
    lua_pop(state, 1);
    if (has_xs || has_ys)
        luaL_error(state, "%s cannot specify both 'source' and 'xs'/'ys'", fn_name);

    Source data;
    data.x = parse_optional_column_ref(state, tbl, "x", fn_name);
    data.y = parse_optional_column_ref(state, tbl, "y", fn_name);
    data.z = parse_optional_column_ref(state, tbl, "z", fn_name);
    data.color_col = parse_optional_column_ref(state, tbl, "color_col", fn_name);
    UiColumnRef size_col;
    if constexpr (points)
        size_col = parse_optional_column_ref(state, tbl, "size_col", fn_name);

    lua_pushstring(state, "color");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v))
            luaL_error(state, "%s 'color' must be a finite number", fn_name);
        data.color = double_to_color_u32(v);
    } else {
        lua_pop(state, 1);
    }

    lua_pushstring(state, "colormap");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TSTRING) {
            lua_pop(state, 1);
            luaL_error(state, "%s 'colormap' must be a string", fn_name);
        }
        std::size_t clen = 0;
        const char* cs = lua_tolstring(state, -1, &clen);
        data.colormap.assign(cs, clen);
        lua_pop(state, 1);
        if (lookup_ui_colormap_id(data.colormap) < 0)
            luaL_error(state, "unknown colormap '%s'. Valid names: %s", data.colormap.c_str(), ui_colormap_names_text());
    } else {
        lua_pop(state, 1);
    }

    auto read_opt_float = [&](const char* key, std::optional<float>& target, bool require_positive) {
        lua_pushstring(state, key);
        lua_rawget(state, tbl);
        if (!lua_isnil(state, -1)) {
            int isnum = 0;
            const double v = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum || !std::isfinite(v) || (require_positive && v <= 0.0)) {
                luaL_error(
                    state,
                    require_positive
                        ? "%s '%s' must be a finite positive number"
                        : "%s '%s' must be a finite number",
                    fn_name, key);
            }
            target = static_cast<float>(v);
            return;
        }
        lua_pop(state, 1);
    };
    read_opt_float("vmin", data.vmin, false);
    read_opt_float("vmax", data.vmax, false);
    if constexpr (points) {
        read_opt_float("size", data.size, true);
    } else {
        read_opt_float("width", data.width, true);

        lua_pushstring(state, "strip");
        lua_rawget(state, tbl);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TBOOLEAN) {
                lua_pop(state, 1);
                luaL_error(state, "%s 'strip' must be a boolean", fn_name);
            }
            data.strip = (lua_toboolean(state, -1) != 0);
        }
        lua_pop(state, 1);
    }

    self->active_backend->area_link_read(UiLinkReadKind::source, slot);
    if (!resolve_ui_raw_source(*self->active_input, slot, &data.source)) {
        self->record_missing_source(slot);
        return true;
    }
    if (data.source.source_id.empty())
        data.source.source_id = self->resolve_key_space(slot, slot);

    read_scene_mark_fields(
        state, self, tbl, fn_name,
        data.key, nullptr, data.key_space, data.auto_highlight, data.selectable,
        data.source.source_id);

    const std::int64_t rows = validate_scene_source_rows_and_cols(
        state, data.source, data.x, data.y, data.z, data.color_col, size_col, fn_name);
    if (rows == 0) {
        self->record_empty_source(slot);
        return true;
    }

    if constexpr (points) {
        data.size_col = std::move(size_col);
        self->active_backend->scene_points_source(id, data);
    } else {
        self->active_backend->scene_lines_source(id, data);
    }
    return true;
}

int l_scene_points(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "points");

    std::size_t id_len = 0;
    const char* id_raw = luaL_checklstring(state, 1, &id_len);
    if (id_len == 0 || id_len > 256)
        luaL_error(state, "scene.points id must be 1..256 bytes");
    luaL_checktype(state, 2, LUA_TTABLE);
    const int tbl = lua_absindex(state, 2);

    if (draw_scene_source<UiSceneSourcePoints>(
            state, self, tbl, std::string_view(id_raw, id_len), "scene.points"))
        return 0;

    lua_pushstring(state, "xs");
    lua_rawget(state, tbl);
    if (!lua_istable(state, -1)) {
        lua_pop(state, 1);
        luaL_error(state, "scene.points requires 'xs' array");
    }
    const int xs_idx = lua_absindex(state, -1);

    lua_pushstring(state, "ys");
    lua_rawget(state, tbl);
    if (!lua_istable(state, -1)) {
        lua_pop(state, 2);
        luaL_error(state, "scene.points requires 'ys' array");
    }
    const int ys_idx = lua_absindex(state, -1);

    const std::size_t n = static_cast<std::size_t>(lua_objlen(state, xs_idx));
    const std::size_t ny = static_cast<std::size_t>(lua_objlen(state, ys_idx));
    if (ny != n) {
        lua_pop(state, 2);
        luaL_error(state, "scene.points 'xs' and 'ys' must have equal length");
    }
    self->consume_scene_points(state, n);

    std::vector<float> xs;
    std::vector<float> ys;
    read_finite_float_array(state, xs_idx, n, xs, "scene.points xs");
    read_finite_float_array(state, ys_idx, n, ys, "scene.points ys");
    lua_pop(state, 2);

    std::vector<float> zs;
    bool has_zs = false;
    lua_pushstring(state, "zs");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "scene.points 'zs' must be an array");
        }
        const int zs_idx = lua_absindex(state, -1);
        if (static_cast<std::size_t>(lua_objlen(state, zs_idx)) != n) {
            lua_pop(state, 1);
            luaL_error(state, "scene.points 'zs' length must match 'xs'");
        }
        read_finite_float_array(state, zs_idx, n, zs, "scene.points zs");
        has_zs = true;
    }
    lua_pop(state, 1);

    std::vector<std::uint32_t> colors;
    bool has_colors = false;
    lua_pushstring(state, "colors");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "scene.points 'colors' must be an array");
        }
        const int c_idx = lua_absindex(state, -1);
        if (static_cast<std::size_t>(lua_objlen(state, c_idx)) != n) {
            lua_pop(state, 1);
            luaL_error(state, "scene.points 'colors' length must match 'xs'");
        }
        read_color_u32_array(state, c_idx, n, colors, "scene.points colors");
        has_colors = true;
    }
    lua_pop(state, 1);

    std::optional<std::uint32_t> uniform_color;
    lua_pushstring(state, "color");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v))
            luaL_error(state, "scene.points 'color' must be a finite number");
        uniform_color = double_to_color_u32(v);
    } else {
        lua_pop(state, 1);
    }

    std::vector<float> radii;
    bool has_radii = false;
    lua_pushstring(state, "radii");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "scene.points 'radii' must be an array");
        }
        const int r_idx = lua_absindex(state, -1);
        if (static_cast<std::size_t>(lua_objlen(state, r_idx)) != n) {
            lua_pop(state, 1);
            luaL_error(state, "scene.points 'radii' length must match 'xs'");
        }
        read_finite_nonneg_float_array(state, r_idx, n, radii, "scene.points radii");
        has_radii = true;
    }
    lua_pop(state, 1);

    std::optional<float> size;
    lua_pushstring(state, "size");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v) || v <= 0.0)
            luaL_error(state, "scene.points 'size' must be a finite positive number");
        size = static_cast<float>(v);
    } else {
        lua_pop(state, 1);
    }

    UiScenePoints pts;
    pts.xs = xs.data();
    pts.ys = ys.data();
    pts.zs = has_zs ? zs.data() : nullptr;
    pts.count = n;
    pts.colors = has_colors ? colors.data() : nullptr;
    pts.color = uniform_color;
    pts.radii = has_radii ? radii.data() : nullptr;
    pts.size = size;
    read_scene_mark_fields(
        state, self, tbl, "scene.points",
        pts.key, &pts.keys, pts.key_space, pts.auto_highlight, pts.selectable, "");
    if (!pts.keys.empty() && pts.keys.size() != n)
        luaL_error(state, "scene.points 'keys' length must match 'xs'");
    self->active_backend->scene_points(std::string_view(id_raw, id_len), pts);
    return 0;
}

int l_scene_lines(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "lines");

    std::size_t id_len = 0;
    const char* id_raw = luaL_checklstring(state, 1, &id_len);
    if (id_len == 0 || id_len > 256)
        luaL_error(state, "scene.lines id must be 1..256 bytes");
    luaL_checktype(state, 2, LUA_TTABLE);
    const int tbl = lua_absindex(state, 2);

    if (draw_scene_source<UiSceneSourceLines>(
            state, self, tbl, std::string_view(id_raw, id_len), "scene.lines"))
        return 0;

    lua_pushstring(state, "xs");
    lua_rawget(state, tbl);
    if (!lua_istable(state, -1)) {
        lua_pop(state, 1);
        luaL_error(state, "scene.lines requires 'xs' array");
    }
    const int xs_idx = lua_absindex(state, -1);

    lua_pushstring(state, "ys");
    lua_rawget(state, tbl);
    if (!lua_istable(state, -1)) {
        lua_pop(state, 2);
        luaL_error(state, "scene.lines requires 'ys' array");
    }
    const int ys_idx = lua_absindex(state, -1);

    const std::size_t n = static_cast<std::size_t>(lua_objlen(state, xs_idx));
    const std::size_t ny = static_cast<std::size_t>(lua_objlen(state, ys_idx));
    if (ny != n) {
        lua_pop(state, 2);
        luaL_error(state, "scene.lines 'xs' and 'ys' must have equal length");
    }
    self->consume_scene_points(state, n);

    std::vector<float> xs;
    std::vector<float> ys;
    read_finite_float_array(state, xs_idx, n, xs, "scene.lines xs");
    read_finite_float_array(state, ys_idx, n, ys, "scene.lines ys");
    lua_pop(state, 2);

    std::vector<float> zs;
    bool has_zs = false;
    lua_pushstring(state, "zs");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "scene.lines 'zs' must be an array");
        }
        const int zs_idx = lua_absindex(state, -1);
        if (static_cast<std::size_t>(lua_objlen(state, zs_idx)) != n) {
            lua_pop(state, 1);
            luaL_error(state, "scene.lines 'zs' length must match 'xs'");
        }
        read_finite_float_array(state, zs_idx, n, zs, "scene.lines zs");
        has_zs = true;
    }
    lua_pop(state, 1);

    std::vector<std::uint32_t> colors;
    bool has_colors = false;
    lua_pushstring(state, "colors");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "scene.lines 'colors' must be an array");
        }
        const int c_idx = lua_absindex(state, -1);
        if (static_cast<std::size_t>(lua_objlen(state, c_idx)) != n) {
            lua_pop(state, 1);
            luaL_error(state, "scene.lines 'colors' length must match 'xs'");
        }
        read_color_u32_array(state, c_idx, n, colors, "scene.lines colors");
        has_colors = true;
    }
    lua_pop(state, 1);

    std::optional<std::uint32_t> uniform_color;
    lua_pushstring(state, "color");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v))
            luaL_error(state, "scene.lines 'color' must be a finite number");
        uniform_color = double_to_color_u32(v);
    } else {
        lua_pop(state, 1);
    }

    std::optional<float> width;
    lua_pushstring(state, "width");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v) || v <= 0.0)
            luaL_error(state, "scene.lines 'width' must be a finite positive number");
        width = static_cast<float>(v);
    } else {
        lua_pop(state, 1);
    }

    bool strip = false;
    lua_pushstring(state, "strip");
    lua_rawget(state, tbl);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TBOOLEAN) {
            lua_pop(state, 1);
            luaL_error(state, "scene.lines 'strip' must be a boolean");
        }
        strip = (lua_toboolean(state, -1) != 0);
    }
    lua_pop(state, 1);

    UiSceneLines lines;
    lines.xs = xs.data();
    lines.ys = ys.data();
    lines.zs = has_zs ? zs.data() : nullptr;
    lines.count = n;
    lines.colors = has_colors ? colors.data() : nullptr;
    lines.color = uniform_color;
    lines.width = width;
    lines.strip = strip;
    read_scene_mark_fields(
        state, self, tbl, "scene.lines",
        lines.key, &lines.keys, lines.key_space, lines.auto_highlight, lines.selectable, "");
    if (!lines.keys.empty()) {
        const bool valid_len =
            (lines.keys.size() == n) || (!strip && n >= 2 && lines.keys.size() == (n / 2));
        if (!valid_len) {
            if (strip)
                luaL_error(state, "scene.lines 'keys' length must match 'xs'");
            else
                luaL_error(state, "scene.lines 'keys' length must match 'xs' or segment count (#xs / 2)");
        }
    }
    self->active_backend->scene_lines(std::string_view(id_raw, id_len), lines);
    return 0;
}

int l_scene_rect(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "rect");

    const UiCanvasRect r = self->active_backend->scene_rect();
    lua_createtable(state, 0, 4);
    lua_pushnumber(state, static_cast<double>(r.x));
    lua_setfield(state, -2, "x");
    lua_pushnumber(state, static_cast<double>(r.y));
    lua_setfield(state, -2, "y");
    lua_pushnumber(state, static_cast<double>(r.w));
    lua_setfield(state, -2, "w");
    lua_pushnumber(state, static_cast<double>(r.h));
    lua_setfield(state, -2, "h");
    lua_setreadonly(state, -1, 1);
    return 1;
}

int l_scene_input(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "input");

    push_scene_input_table(state, self->active_backend->scene_input());
    return 1;
}

int l_scene_world_to_pixels(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "world_to_pixels");

    const double x = check_finite_number(state, 1, "scene.world_to_pixels x");
    const double y = check_finite_number(state, 2, "scene.world_to_pixels y");
    const double z = opt_finite_number(state, 3, 0.0, "scene.world_to_pixels z");
    const auto [px, py] = self->active_backend->scene_world_to_pixels(x, y, z);
    lua_pushnumber(state, static_cast<double>(px));
    lua_pushnumber(state, static_cast<double>(py));
    return 2;
}

int l_scene_pixels_to_world(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "pixels_to_world");

    const float px = static_cast<float>(check_finite_number(state, 1, "scene.pixels_to_world px"));
    const float py = static_cast<float>(check_finite_number(state, 2, "scene.pixels_to_world py"));
    const double z = opt_finite_number(state, 3, 0.0, "scene.pixels_to_world z");
    const auto [wx, wy, wz] = self->active_backend->scene_pixels_to_world(px, py, z);
    lua_pushnumber(state, wx);
    lua_pushnumber(state, wy);
    lua_pushnumber(state, wz);
    return 3;
}

int l_scene_draw_line(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "draw_line");
    self->guard.consume_canvas_primitives(state, 1);

    const float x1 = static_cast<float>(check_finite_number(state, 1, "scene draw_line x1"));
    const float y1 = static_cast<float>(check_finite_number(state, 2, "scene draw_line y1"));
    const float x2 = static_cast<float>(check_finite_number(state, 3, "scene draw_line x2"));
    const float y2 = static_cast<float>(check_finite_number(state, 4, "scene draw_line y2"));
    const std::uint32_t color = check_color_u32(state, 5);
    const float thickness =
        std::max(0.0f, static_cast<float>(opt_finite_number(state, 6, 1.0, "scene draw_line thickness")));
    self->active_backend->scene_draw_line(x1, y1, x2, y2, color, thickness);
    return 0;
}

int l_scene_draw_rect(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "draw_rect");
    self->guard.consume_canvas_primitives(state, 1);

    const float x = static_cast<float>(check_finite_number(state, 1, "scene draw_rect x"));
    const float y = static_cast<float>(check_finite_number(state, 2, "scene draw_rect y"));
    const float w = static_cast<float>(check_finite_number(state, 3, "scene draw_rect w"));
    const float h = static_cast<float>(check_finite_number(state, 4, "scene draw_rect h"));
    const std::uint32_t color = check_color_u32(state, 5);
    const float thickness =
        std::max(0.0f, static_cast<float>(opt_finite_number(state, 6, 1.0, "scene draw_rect thickness")));
    self->active_backend->scene_draw_rect(x, y, w, h, color, thickness);
    return 0;
}

int l_scene_draw_rect_filled(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "draw_rect_filled");
    self->guard.consume_canvas_primitives(state, 1);

    const float x = static_cast<float>(check_finite_number(state, 1, "scene draw_rect_filled x"));
    const float y = static_cast<float>(check_finite_number(state, 2, "scene draw_rect_filled y"));
    const float w = static_cast<float>(check_finite_number(state, 3, "scene draw_rect_filled w"));
    const float h = static_cast<float>(check_finite_number(state, 4, "scene draw_rect_filled h"));
    const std::uint32_t color = check_color_u32(state, 5);
    self->active_backend->scene_draw_rect_filled(x, y, w, h, color);
    return 0;
}

int l_scene_draw_circle(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "draw_circle");
    self->guard.consume_canvas_primitives(state, 1);

    const float cx = static_cast<float>(check_finite_number(state, 1, "scene draw_circle cx"));
    const float cy = static_cast<float>(check_finite_number(state, 2, "scene draw_circle cy"));
    const float r = static_cast<float>(check_finite_number(state, 3, "scene draw_circle r"));
    const std::uint32_t color = check_color_u32(state, 4);
    const float thickness =
        std::max(0.0f, static_cast<float>(opt_finite_number(state, 5, 1.0, "scene draw_circle thickness")));
    self->active_backend->scene_draw_circle(cx, cy, r, color, thickness);
    return 0;
}

int l_scene_draw_circle_filled(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "draw_circle_filled");
    self->guard.consume_canvas_primitives(state, 1);

    const float cx = static_cast<float>(check_finite_number(state, 1, "scene draw_circle_filled cx"));
    const float cy = static_cast<float>(check_finite_number(state, 2, "scene draw_circle_filled cy"));
    const float r = static_cast<float>(check_finite_number(state, 3, "scene draw_circle_filled r"));
    const std::uint32_t color = check_color_u32(state, 4);
    self->active_backend->scene_draw_circle_filled(cx, cy, r, color);
    return 0;
}

int l_scene_draw_text(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "draw_text");
    self->guard.consume_canvas_primitives(state, 1);

    const float x = static_cast<float>(check_finite_number(state, 1, "scene draw_text x"));
    const float y = static_cast<float>(check_finite_number(state, 2, "scene draw_text y"));
    std::size_t len = 0;
    const char* text = luaL_checklstring(state, 3, &len);
    const std::uint32_t color = check_color_u32(state, 4);
    bool mono = false;
    if (!lua_isnoneornil(state, 5)) {
        luaL_checktype(state, 5, LUA_TBOOLEAN);
        mono = (lua_toboolean(state, 5) != 0);
    }
    self->active_backend->scene_draw_text(x, y, std::string_view(text, len), color, mono);
    return 0;
}

int l_scene_finish(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_scene_open(state, self, "finish");

    self->notify_scene_pre_render();
    self->draw.stage_hit(*self->active_backend, self->gestures);
    self->draw.end();
    self->path.reset();
    UiSceneInput inp = self->active_backend->scene_finish();
    if (inp.hover_pick.has_value() || inp.pick.has_value()) {
        UiSourceMarkPick mp;
        mp.hover_pick = inp.hover_pick;
        mp.click_pick = inp.pick;
        self->ingest_mark_pick(mp, /*selectable=*/true);
        if (inp.hover_pick.has_value()) {
            const std::string sp = self->resolve_key_space(inp.hover_pick->space.value_or(""), "default");
            auto it = self->picks.key_spaces().find(sp);
            if (it != self->picks.key_spaces().end() && it->second.hovered.has_value())
                inp.hover_pick = it->second.hovered;
        }
        if (inp.pick.has_value()) {
            const std::string sp = self->resolve_key_space(inp.pick->space.value_or(""), "default");
            auto it = self->picks.key_spaces().find(sp);
            if (it != self->picks.key_spaces().end() && it->second.selection.has_value())
                inp.pick = it->second.selection;
        }
    }
    push_scene_input_table(state, inp);
    return 1;
}

}  // namespace

void register_scene_library(lua_State* L) {
    static const luaL_Reg kSceneFuncs[] = {
        {"begin", &l_scene_begin},
        {"points", &l_scene_points},
        {"lines", &l_scene_lines},
        {"rect", &l_scene_rect},
        {"input", &l_scene_input},
        {"world_to_pixels", &l_scene_world_to_pixels},
        {"pixels_to_world", &l_scene_pixels_to_world},
        {"draw_line", &l_scene_draw_line},
        {"draw_rect", &l_scene_draw_rect},
        {"draw_rect_filled", &l_scene_draw_rect_filled},
        {"draw_circle", &l_scene_draw_circle},
        {"draw_circle_filled", &l_scene_draw_circle_filled},
        {"draw_text", &l_scene_draw_text},
        {"finish", &l_scene_finish},
        {nullptr, nullptr},
    };
    register_table_funcs(L, "scene", kSceneFuncs);
}

}  // namespace caliper_ui
