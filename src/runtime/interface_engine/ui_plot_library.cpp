#include "runtime/interface_engine/ui_plot_library.h"

#include "runtime/interface_engine/ui_draw_scope.h"
#include "runtime/interface_engine/ui_luau_value.h"
#include "runtime/interface_engine/ui_source_table.h"
#include "runtime/interface_engine/ui_vm_args.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {

namespace {

bool is_valid_marker_name(std::string_view name) {
    return name == "none" ||
           name == "circle" ||
           name == "square" ||
           name == "diamond" ||
           name == "up" ||
           name == "down" ||
           name == "left" ||
           name == "right" ||
           name == "cross" ||
           name == "plus" ||
           name == "asterisk";
}

bool is_plot_style_table(lua_State* state, int idx) {
    if (!lua_istable(state, idx))
        return false;
    const int abs_idx = lua_absindex(state, idx);
    if (lua_objlen(state, abs_idx) != 0)
        return false;

    bool found_string_key = false;
    lua_pushnil(state);
    while (lua_next(state, abs_idx) != 0) {
        if (lua_type(state, -2) == LUA_TSTRING) {
            found_string_key = true;
            lua_pop(state, 2);
            break;
        }
        lua_pop(state, 1);
    }
    return found_string_key;
}

void register_plot_series_marks(
    UiVm::Impl* self,
    const std::vector<double>& xs,
    const std::vector<double>& ys,
    std::size_t count,
    const UiPlotSpec& style) {
    if (!self || !self->draw.plot_open() || !self->active_backend || count == 0)
        return;
    if (!style.keys.empty()) {
        const std::size_t n = std::min(count, style.keys.size());
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]))
                continue;
            const auto [px, py] = self->active_backend->plot_to_local_pixels(xs[i], ys[i]);
            register_mark_surface_px(self, style.keys[i].is_string() ? UiMarkKey::from_string(style.keys[i].str_value) : UiMarkKey::from_number(style.keys[i].num_value), style.key_space, px, py);
        }
    } else if (style.key.has_value()) {
        double sum_x = 0.0;
        double sum_y = 0.0;
        std::size_t valid = 0;
        for (std::size_t i = 0; i < count; ++i) {
            if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]))
                continue;
            sum_x += xs[i];
            sum_y += ys[i];
            ++valid;
        }
        if (valid > 0) {
            const auto [px, py] = self->active_backend->plot_to_local_pixels(
                sum_x / static_cast<double>(valid),
                sum_y / static_cast<double>(valid));
            register_mark_surface_px(self, style.key->is_string() ? UiMarkKey::from_string(style.key->str_value) : UiMarkKey::from_number(style.key->num_value), style.key_space, px, py);
        }
    }
}

UiPlotSpec parse_plot_style(lua_State* state, int idx) {
    luaL_checktype(state, idx, LUA_TTABLE);
    const int abs_idx = lua_absindex(state, idx);
    UiPlotSpec out;

    auto read_opt_color = [&](const char* key, std::optional<std::uint32_t>& target) {
        lua_pushstring(state, key);
        lua_rawget(state, abs_idx);
        if (!lua_isnil(state, -1)) {
            int isnum = 0;
            const double v = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum || !std::isfinite(v))
                luaL_error(state, "plot style '%s' must be a finite number", key);
            target = double_to_color_u32(v);
            return;
        }
        lua_pop(state, 1);
    };

    auto read_opt_pos_float = [&](const char* key, std::optional<float>& target) {
        lua_pushstring(state, key);
        lua_rawget(state, abs_idx);
        if (!lua_isnil(state, -1)) {
            int isnum = 0;
            const double v = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum || !std::isfinite(v) || v <= 0.0)
                luaL_error(state, "plot style '%s' must be a finite positive number", key);
            target = static_cast<float>(v);
            return;
        }
        lua_pop(state, 1);
    };

    auto read_opt_bool = [&](const char* key, bool& target) {
        lua_pushstring(state, key);
        lua_rawget(state, abs_idx);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TBOOLEAN) {
                lua_pop(state, 1);
                luaL_error(state, "plot style '%s' must be a boolean", key);
            }
            target = (lua_toboolean(state, -1) != 0);
        }
        lua_pop(state, 1);
    };

    auto read_opt_str = [&](const char* key, std::string& target) {
        lua_pushstring(state, key);
        lua_rawget(state, abs_idx);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TSTRING) {
                lua_pop(state, 1);
                luaL_error(state, "plot style '%s' must be a string", key);
            }
            std::size_t slen = 0;
            const char* s = lua_tolstring(state, -1, &slen);
            target.assign(s, slen);
        }
        lua_pop(state, 1);
    };

    read_opt_color("color", out.color);
    read_opt_pos_float("line_weight", out.line_weight);
    read_opt_color("fill_color", out.fill_color);

    lua_pushstring(state, "fill_alpha");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v))
            luaL_error(state, "plot style 'fill_alpha' must be a finite number");
        out.fill_alpha = static_cast<float>(std::max(0.0, std::min(1.0, v)));
    } else {
        lua_pop(state, 1);
    }

    lua_pushstring(state, "marker");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TSTRING) {
            lua_pop(state, 1);
            luaL_error(state, "plot style 'marker' must be a string");
        }
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, -1, &slen);
        const std::string marker_name(s, slen);
        lua_pop(state, 1);
        if (!is_valid_marker_name(marker_name))
            luaL_error(state, "unknown plot marker '%s'", marker_name.c_str());
        out.marker = marker_name;
    } else {
        lua_pop(state, 1);
    }

    read_opt_pos_float("marker_size", out.marker_size);

    lua_pushstring(state, "bar_size");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v) || v <= 0.0)
            luaL_error(state, "plot style 'bar_size' must be a finite positive number");
        out.bar_size = v;
    } else {
        lua_pop(state, 1);
    }

    read_opt_bool("horizontal", out.horizontal);

    lua_pushstring(state, "key");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        UiPickKey pk;
        if (!parse_lua_pick_key(state, -1, &pk, "plot style 'key'")) {
            lua_pop(state, 1);
            luaL_error(state, "plot style 'key' must be a finite number or non-empty string");
        }
        out.key = std::move(pk);
    }
    lua_pop(state, 1);

    lua_pushstring(state, "keys");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        out.keys = parse_lua_pick_keys_array(state, -1, "plot style 'keys'");
    }
    lua_pop(state, 1);

    read_opt_str("key_space", out.key_space);
    read_opt_str("source", out.source);
    out.x = parse_optional_column_ref(state, abs_idx, "x", "plot style");
    out.y = parse_optional_column_ref(state, abs_idx, "y", "plot style");
    read_opt_bool("auto_highlight", out.auto_highlight);
    read_opt_bool("selectable", out.selectable);

    return out;
}

void read_number_array(
    lua_State* state,
    int idx,
    std::size_t count,
    std::vector<double>& out,
    const char* what,
    bool require_finite = false,
    UiVm::Impl* self = nullptr,
    std::string_view nan_source = {}) {
    out.resize(count);
    bool saw_nonfinite = false;
    for (std::size_t i = 0; i < count; ++i) {
        lua_rawgeti(state, idx, static_cast<int>(i) + 1);
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (isnum && !std::isfinite(v))
            saw_nonfinite = true;
        if (!isnum || (require_finite && !std::isfinite(v))) {
            if (saw_nonfinite && self)
                self->record_nan_source(nan_source.empty() ? std::string(what) : std::string(nan_source));
            luaL_error(
                state,
                require_finite ? "%s element %d must be a finite number" : "%s element %d must be a number",
                what,
                static_cast<int>(i) + 1);
        }
        out[i] = v;
    }
    if (saw_nonfinite && self)
        self->record_nan_source(nan_source.empty() ? std::string(what) : std::string(nan_source));
}

void fill_index_xs(std::size_t count, std::vector<double>& xs) {
    xs.resize(count);
    for (std::size_t i = 0; i < count; ++i)
        xs[i] = static_cast<double>(i);
}

// ---- plot module -----------------------------------------------------------

int l_plot_begin(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->before_ui_or_plot_call(state);
    if (self->draw.plot_open())
        luaL_error(state, "nested plot begin is not allowed");
    if (self->draw.scene_open())
        luaL_error(state, "plot.begin cannot be called inside scene.begin");
    self->guard.consume_widget(state);

    std::size_t len = 0;
    const char* title = luaL_checklstring(state, 1, &len);

    UiPlotOptions opts;
    if (!lua_isnoneornil(state, 2)) {
        luaL_checktype(state, 2, LUA_TTABLE);

        auto read_opt_float = [&](const char* key, float& target) {
            lua_pushstring(state, key);
            lua_rawget(state, 2);
            if (!lua_isnil(state, -1)) {
                int isnum = 0;
                const double v = lua_tonumberx(state, -1, &isnum);
                lua_pop(state, 1);
                if (!isnum || !std::isfinite(v))
                    luaL_error(state, "plot option '%s' must be a finite number", key);
                target = static_cast<float>(v);
                return;
            }
            lua_pop(state, 1);
        };

        auto read_opt_double = [&](const char* key, std::optional<double>& target) {
            lua_pushstring(state, key);
            lua_rawget(state, 2);
            if (!lua_isnil(state, -1)) {
                int isnum = 0;
                const double v = lua_tonumberx(state, -1, &isnum);
                lua_pop(state, 1);
                if (!isnum || !std::isfinite(v))
                    luaL_error(state, "plot option '%s' must be a finite number", key);
                target = v;
                return;
            }
            lua_pop(state, 1);
        };

        auto read_opt_string = [&](const char* key, std::string& target) {
            lua_pushstring(state, key);
            lua_rawget(state, 2);
            if (!lua_isnil(state, -1)) {
                if (lua_type(state, -1) != LUA_TSTRING) {
                    lua_pop(state, 1);
                    luaL_error(state, "plot option '%s' must be a string", key);
                }
                std::size_t slen = 0;
                const char* s = lua_tolstring(state, -1, &slen);
                target.assign(s, slen);
            }
            lua_pop(state, 1);
        };

        auto read_opt_bool = [&](const char* key, bool& target) {
            lua_pushstring(state, key);
            lua_rawget(state, 2);
            if (!lua_isnil(state, -1)) {
                if (lua_type(state, -1) != LUA_TBOOLEAN) {
                    lua_pop(state, 1);
                    luaL_error(state, "plot option '%s' must be a boolean", key);
                }
                target = (lua_toboolean(state, -1) != 0);
            }
            lua_pop(state, 1);
        };

        auto read_opt_tribool = [&](const char* key, std::optional<bool>& target) {
            lua_pushstring(state, key);
            lua_rawget(state, 2);
            if (!lua_isnil(state, -1)) {
                if (lua_type(state, -1) != LUA_TBOOLEAN) {
                    lua_pop(state, 1);
                    luaL_error(state, "plot option '%s' must be a boolean", key);
                }
                target = (lua_toboolean(state, -1) != 0);
            }
            lua_pop(state, 1);
        };

        read_opt_float("width", opts.width);
        read_opt_float("height", opts.height);
        read_opt_string("x_label", opts.x_label);
        read_opt_string("y_label", opts.y_label);
        read_opt_double("x_min", opts.x_min);
        read_opt_double("x_max", opts.x_max);
        read_opt_double("y_min", opts.y_min);
        read_opt_double("y_max", opts.y_max);
        read_opt_bool("x_log", opts.x_log);
        read_opt_bool("y_log", opts.y_log);
        read_opt_tribool("legend", opts.legend);
        read_opt_bool("panel_style", opts.panel_style);
        read_opt_bool("no_inputs", opts.no_inputs);
        read_opt_bool("auto_fit_x", opts.auto_fit_x);
        read_opt_bool("auto_fit_y", opts.auto_fit_y);
        read_opt_bool("log_ticks_x", opts.log_ticks_x);
        read_opt_bool("log_ticks_y", opts.log_ticks_y);
        read_opt_double("log_x_min", opts.log_x_min);
        read_opt_double("log_x_max", opts.log_x_max);
        read_opt_double("log_y_min", opts.log_y_min);
        read_opt_double("log_y_max", opts.log_y_max);
    }

    const std::string plot_hit_key = "plot:" + std::string(title, len);
    self->active_backend->set_next_plot_suppress_pan(
        self->gestures.scope_suppresses_navigation(plot_hit_key));
    self->active_backend->set_next_plot_capture_active(
        self->gestures.scope_has_active_capture(plot_hit_key));

    const bool opened = self->active_backend->plot_begin(std::string_view(title, len), opts);
    if (opened) {
        self->draw.begin(UiDrawScope::Surface::Plot, plot_hit_key, self->gestures);
        self->path.reset();
    }
    lua_pushboolean(state, opened ? 1 : 0);
    return 1;
}

int l_plot_line(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->before_ui_or_plot_call(state);
    std::size_t len = 0;
    const char* label = luaL_checklstring(state, 1, &len);
    if (lua_type(state, 2) == LUA_TSTRING) {
        const std::string slot = luaL_checkstring(state, 2);
        const auto it = self->active_input->series.find(slot);
        if (it == self->active_input->series.end()) {
            self->record_missing_source(slot, "plot.line(" + slot + ")");
            return 0;
        }
        const UiSeriesData& series = it->second;
        const std::size_t count = std::min(series.x.size(), series.y.size());
        if (count == 0) self->record_empty_source("plot.line(" + slot + ")");
        UiPlotSpec style = lua_isnoneornil(state, 3) ? UiPlotSpec{} : parse_plot_style(state, 3);
        self->consume_plot_points(state, count);
        self->reserve_plot_markers(state, style, count, /*scatter=*/false);
        const bool standalone = !self->draw.plot_open();
        if (standalone) self->guard.consume_widget(state);
        if (!standalone || self->active_backend->plot_begin(std::string_view(label, len), {})) {
            self->active_backend->plot_line_ex(std::string_view(label, len), series.x.data(), series.y.data(), count, style);
            if (standalone)
                self->active_backend->plot_finish();
            else
                register_plot_series_marks(self, series.x, series.y, count, style);
        }
        return 0;
    }
    luaL_checktype(state, 2, LUA_TTABLE);

    bool has_two_arrays = false;
    bool has_style = false;
    UiPlotSpec style;

    if (!lua_isnoneornil(state, 4)) {
        has_two_arrays = true;
        luaL_checktype(state, 3, LUA_TTABLE);
        style = parse_plot_style(state, 4);
        has_style = true;
    } else if (!lua_isnoneornil(state, 3)) {
        if (is_plot_style_table(state, 3)) {
            style = parse_plot_style(state, 3);
            has_style = true;
        } else {
            has_two_arrays = true;
            luaL_checktype(state, 3, LUA_TTABLE);
        }
    }

    const std::string nan_tag = "plot.line(" + std::string(label, len) + ")";
    std::vector<double> xs;
    std::vector<double> ys;
    if (has_two_arrays) {
        const int nx = lua_objlen(state, 2);
        const int ny = lua_objlen(state, 3);
        const std::size_t count = static_cast<std::size_t>(std::max(0, std::min(nx, ny)));
        self->consume_plot_points(state, count);
        read_number_array(state, 2, count, xs, "plot line x array", false, self, nan_tag);
        read_number_array(state, 3, count, ys, "plot line y array", false, self, nan_tag);
    } else {
        const int ny = lua_objlen(state, 2);
        const std::size_t count = static_cast<std::size_t>(std::max(0, ny));
        self->consume_plot_points(state, count);
        fill_index_xs(count, xs);
        read_number_array(state, 2, count, ys, "plot line y array", false, self, nan_tag);
    }

    if (has_style)
        self->reserve_plot_markers(state, style, ys.size(), /*scatter=*/false);
    const std::string_view label_sv(label, len);
    auto emit = [&]() {
        if (has_style)
            self->active_backend->plot_line_ex(label_sv, xs.data(), ys.data(), ys.size(), style);
        else
            self->active_backend->plot_line(label_sv, xs.data(), ys.data(), ys.size());
    };

    if (!self->draw.plot_open()) {
        self->guard.consume_widget(state);
        UiPlotOptions default_opts;
        if (self->active_backend->plot_begin(label_sv, default_opts)) {
            emit();
            self->active_backend->plot_finish();
        }
    } else {
        emit();
        if (has_style)
            register_plot_series_marks(self, xs, ys, ys.size(), style);
    }
    return 0;
}

int plot_scatter_impl(lua_State* state, bool three_d) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->before_ui_or_plot_call(state);
    std::size_t len = 0;
    const char* label = luaL_checklstring(state, 1, &len);
    const std::string_view label_sv(label, len);

    if (three_d) {
        if (self->draw.plot_open() || self->draw.scene_open()) luaL_error(state, "plot.scatter3d cannot nest inside a plot or scene");
        luaL_checktype(state, 2, LUA_TSTRING);
    }
    // Keep PlotSpec calls on the linked-pick path. Stock panels supply native marker options.
    bool native_markers = three_d;
    if (!native_markers && lua_istable(state, 3)) {
        for (const char* field : {"color_col", "size_col", "size"}) {
            lua_getfield(state, 3, field);
            native_markers = native_markers || !lua_isnil(state, -1);
            lua_pop(state, 1);
        }
    }
    if (native_markers && lua_type(state, 2) == LUA_TSTRING) {
        std::size_t slen = 0;
        const char* slot = lua_tolstring(state, 2, &slen);
        UiPlotSourcePoints req;
        self->active_backend->area_link_read(UiLinkReadKind::source, std::string_view(slot, slen));
        if (!self->active_input || !resolve_ui_raw_source(*self->active_input, std::string_view(slot, slen), &req.source))
            return 0;
        const auto rows = req.source.shape.empty() ? 0 : std::max<std::int64_t>(0, req.source.shape[0]);
        self->consume_plot_points(state, static_cast<std::size_t>(std::min<std::uint64_t>(
            rows, std::numeric_limits<std::size_t>::max())));
        if (!lua_isnoneornil(state, 3)) {
            luaL_checktype(state, 3, LUA_TTABLE);
            auto read_col = [&](const char* key, UiColumnRef& dst) {
                lua_pushstring(state, key);
                lua_rawget(state, 3);
                if (!lua_isnil(state, -1)) {
                    if (lua_type(state, -1) == LUA_TNUMBER) {
                        const double d = lua_tonumber(state, -1);
                        // Native markers can address every column of the source that fits UiColumnRef.
                        dst.index_1based = check_column_index(state, d, key,
                            three_d ? "plot.scatter3d" : "plot.scatter", std::numeric_limits<int>::max());
                    } else if (lua_type(state, -1) == LUA_TSTRING) {
                        std::size_t clen = 0;
                        const char* cs = lua_tolstring(state, -1, &clen);
                        dst.name.assign(cs, clen);
                    }
                }
                lua_pop(state, 1);
            };
            read_col("x", req.x);
            read_col("y", req.y);
            if (three_d) read_col("z", req.z);
            read_col("color_col", req.color_col);
            read_col("size_col", req.size_col);

            lua_pushstring(state, "color");
            lua_rawget(state, 3);
            if (!lua_isnil(state, -1)) {
                int isnum = 0;
                const double v = lua_tonumberx(state, -1, &isnum);
                if (isnum && std::isfinite(v) && v >= 0.0)
                    req.color = static_cast<std::uint32_t>(v);
            }
            lua_pop(state, 1);

            lua_pushstring(state, "size");
            lua_rawget(state, 3);
            if (!lua_isnil(state, -1)) {
                int isnum = 0;
                const double v = lua_tonumberx(state, -1, &isnum);
                if (isnum && std::isfinite(v) && v > 0.0)
                    req.size = static_cast<float>(v);
            }
            lua_pop(state, 1);
        }
        if (three_d) {
            self->guard.consume_widget(state);
            UiPlot3DOptions opts;
            if (lua_istable(state, 3)) {
                auto number = [&](const char* key, float& value) {
                    lua_getfield(state, 3, key);
                    if (!lua_isnil(state, -1)) value = check_finite_float(state, -1, key);
                    lua_pop(state, 1);
                };
                auto label = [&](const char* key, std::string& value) {
                    lua_getfield(state, 3, key);
                    if (!lua_isnil(state, -1)) value = luaL_checkstring(state, -1);
                    lua_pop(state, 1);
                };
                number("width", opts.width); number("height", opts.height);
                label("x_label", opts.x_label); label("y_label", opts.y_label); label("z_label", opts.z_label);
                lua_getfield(state, 3, "fit");
                if (!lua_isnil(state, -1)) opts.fit = lua_toboolean(state, -1);
                lua_pop(state, 1);
            }
            self->active_backend->plot_scatter3d_source(label_sv, req, opts);
            return 0;
        }
        if (!self->draw.plot_open()) {
            self->guard.consume_widget(state);
            UiPlotOptions default_opts;
            if (self->active_backend->plot_begin(label_sv, default_opts)) {
                self->active_backend->plot_scatter_source(label_sv, req);
                self->active_backend->plot_finish();
            }
        } else {
            self->active_backend->plot_scatter_source(label_sv, req);
        }
        return 0;
    }

    UiPlotSpec style;
    std::vector<double> xs;
    std::vector<double> ys;
    std::size_t count = 0;

    std::string source_slot;
    if (lua_type(state, 2) == LUA_TSTRING) {
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, 2, &slen);
        source_slot.assign(s, slen);
        if (!lua_isnoneornil(state, 3))
            style = parse_plot_style(state, 3);
    } else if (is_plot_style_table(state, 2)) {
        style = parse_plot_style(state, 2);
        source_slot = style.source;
        if (source_slot.empty())
            luaL_error(state, "plot.scatter options table requires 'source'");
    }

    if (!source_slot.empty()) {
        UiRawSource raw;
        self->active_backend->area_link_read(UiLinkReadKind::source, source_slot);
        if (!resolve_ui_raw_source(*self->active_input, source_slot, &raw)) {
            self->record_missing_source(source_slot);
            return 0;
        }
        std::size_t rows = 0;
        std::size_t ncols = 0;
        if (!read_source_plot_table_dims(raw, &rows, &ncols, /*allow_1d=*/false) || ncols < 2) {
            if (rows == 0) {
                self->record_empty_source(source_slot);
                return 0;
            }
            luaL_error(state, "plot.scatter source '%s' must have at least 2 columns", source_slot.c_str());
        }

        std::size_t x_col = 0;
        std::size_t y_col = 1;
        if (style.x.present()) {
            if (!resolve_plot_source_col(raw, style.x, ncols, &x_col))
                luaL_error(state, "plot.scatter 'x' column not found in source '%s'", source_slot.c_str());
        } else {
            UiColumnRef def_x;
            def_x.name = "x";
            if (!resolve_plot_source_col(raw, def_x, ncols, &x_col))
                x_col = 0;
        }
        if (style.y.present()) {
            if (!resolve_plot_source_col(raw, style.y, ncols, &y_col))
                luaL_error(state, "plot.scatter 'y' column not found in source '%s'", source_slot.c_str());
        } else {
            UiColumnRef def_y;
            def_y.name = "y";
            if (!resolve_plot_source_col(raw, def_y, ncols, &y_col))
                y_col = (x_col == 0 && ncols >= 2) ? 1 : 0;
        }

        count = std::min(rows, limits::kPlotPointsMax);
        self->consume_plot_points(state, count);
        xs.resize(count);
        ys.resize(count);
        bool saw_nan = false;
        for (std::size_t i = 0; i < count; ++i) {
            xs[i] = read_plot_source_cell(raw, i, x_col, ncols);
            ys[i] = read_plot_source_cell(raw, i, y_col, ncols);
            if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]))
                saw_nan = true;
        }
        if (saw_nan)
            self->record_nan_source("plot.scatter(" + std::string(label, len) + ")");

        const std::string def_space = !raw.source_id.empty()
            ? self->resolve_key_space(raw.source_id, raw.source_id)
            : self->resolve_key_space(source_slot, source_slot);
        style.key_space = self->resolve_key_space(style.key_space, def_space);
    } else {
        luaL_checktype(state, 2, LUA_TTABLE);
        luaL_checktype(state, 3, LUA_TTABLE);
        if (!lua_isnoneornil(state, 4))
            style = parse_plot_style(state, 4);

        const int nx = lua_objlen(state, 2);
        const int ny = lua_objlen(state, 3);
        count = static_cast<std::size_t>(std::max(0, std::min(nx, ny)));
        self->consume_plot_points(state, count);

        const std::string nan_tag = "plot.scatter(" + std::string(label, len) + ")";
        read_number_array(state, 2, count, xs, "plot scatter x array", false, self, nan_tag);
        read_number_array(state, 3, count, ys, "plot scatter y array", false, self, nan_tag);

        if (!style.key_space.empty()) {
            style.key_space = self->resolve_key_space(style.key_space, "default");
        } else if (style.key.has_value() || !style.keys.empty()) {
            style.key_space = "default";
        }
    }

    if (!style.keys.empty() && style.keys.size() != count)
        luaL_error(state, "plot.scatter 'keys' length must match point count");
    self->reserve_plot_markers(state, style, count, /*scatter=*/true);

    if (!self->draw.plot_open()) {
        self->guard.consume_widget(state);
        UiPlotOptions default_opts;
        if (self->active_backend->plot_begin(label_sv, default_opts)) {
            self->active_backend->plot_scatter(label_sv, xs.data(), ys.data(), count, style);
            self->ingest_backend_mark_pick(style.selectable);
            self->active_backend->plot_finish();
        }
    } else {
        self->active_backend->plot_scatter(label_sv, xs.data(), ys.data(), count, style);
        register_plot_series_marks(self, xs, ys, count, style);
        self->ingest_backend_mark_pick(style.selectable);
    }
    return 0;
}

int l_plot_scatter(lua_State* state) { return plot_scatter_impl(state, false); }
int l_plot_scatter3d(lua_State* state) { return plot_scatter_impl(state, true); }

int l_plot_bars(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->before_ui_or_plot_call(state);
    std::size_t len = 0;
    const char* label = luaL_checklstring(state, 1, &len);

    UiPlotSpec style;
    std::vector<double> xs;
    std::vector<double> ys;
    std::size_t count = 0;

    std::string source_slot;
    if (lua_type(state, 2) == LUA_TSTRING) {
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, 2, &slen);
        source_slot.assign(s, slen);
        if (!lua_isnoneornil(state, 3))
            style = parse_plot_style(state, 3);
    } else if (is_plot_style_table(state, 2)) {
        style = parse_plot_style(state, 2);
        source_slot = style.source;
        if (source_slot.empty())
            luaL_error(state, "plot.bars options table requires 'source'");
    }

    if (!source_slot.empty()) {
        UiRawSource raw;
        self->active_backend->area_link_read(UiLinkReadKind::source, source_slot);
        if (!resolve_ui_raw_source(*self->active_input, source_slot, &raw)) {
            self->record_missing_source(source_slot);
            return 0;
        }
        std::size_t rows = 0;
        std::size_t ncols = 0;
        if (!read_source_plot_table_dims(raw, &rows, &ncols, /*allow_1d=*/true)) {
            self->record_empty_source(source_slot);
            return 0;
        }

        bool use_index_x = false;
        std::size_t x_col = 0;
        std::size_t y_col = 0;
        if (style.x.present()) {
            if (!resolve_plot_source_col(raw, style.x, ncols, &x_col))
                luaL_error(state, "plot.bars 'x' column not found in source '%s'", source_slot.c_str());
        } else if (style.y.present() || ncols == 1) {
            use_index_x = true;
        } else {
            UiColumnRef def_x;
            def_x.name = "x";
            if (!resolve_plot_source_col(raw, def_x, ncols, &x_col))
                x_col = 0;
            if (!std::isfinite(read_plot_source_cell(raw, 0, x_col, ncols)))
                use_index_x = true;
        }

        if (style.y.present()) {
            if (!resolve_plot_source_col(raw, style.y, ncols, &y_col))
                luaL_error(state, "plot.bars 'y' column not found in source '%s'", source_slot.c_str());
        } else if (ncols == 1) {
            y_col = 0;
        } else {
            UiColumnRef def_y;
            def_y.name = "y";
            if (!resolve_plot_source_col(raw, def_y, ncols, &y_col))
                y_col = (!use_index_x && x_col == 0) ? 1 : (ncols >= 2 ? 1 : 0);
        }

        count = std::min(rows, limits::kPlotPointsMax);
        self->consume_plot_points(state, count);
        xs.resize(count);
        ys.resize(count);
        bool saw_nan = false;
        for (std::size_t i = 0; i < count; ++i) {
            xs[i] = use_index_x ? static_cast<double>(i) : read_plot_source_cell(raw, i, x_col, ncols);
            ys[i] = read_plot_source_cell(raw, i, y_col, ncols);
            if (!std::isfinite(xs[i]) || !std::isfinite(ys[i]))
                saw_nan = true;
        }
        if (saw_nan)
            self->record_nan_source("plot.bars(" + std::string(label, len) + ")");

        const std::string def_space = !raw.source_id.empty()
            ? self->resolve_key_space(raw.source_id, raw.source_id)
            : self->resolve_key_space(source_slot, source_slot);
        style.key_space = self->resolve_key_space(style.key_space, def_space);
    } else {
        luaL_checktype(state, 2, LUA_TTABLE);
        bool has_two_arrays = false;
        if (!lua_isnoneornil(state, 4)) {
            has_two_arrays = true;
            luaL_checktype(state, 3, LUA_TTABLE);
            style = parse_plot_style(state, 4);
        } else if (!lua_isnoneornil(state, 3)) {
            if (is_plot_style_table(state, 3)) {
                style = parse_plot_style(state, 3);
            } else {
                has_two_arrays = true;
                luaL_checktype(state, 3, LUA_TTABLE);
            }
        }

        const std::string nan_tag = "plot.bars(" + std::string(label, len) + ")";
        if (has_two_arrays) {
            const int nx = lua_objlen(state, 2);
            const int ny = lua_objlen(state, 3);
            count = static_cast<std::size_t>(std::max(0, std::min(nx, ny)));
            self->consume_plot_points(state, count);
            read_number_array(state, 2, count, xs, "plot bars x array", false, self, nan_tag);
            read_number_array(state, 3, count, ys, "plot bars y array", false, self, nan_tag);
        } else {
            const int ny = lua_objlen(state, 2);
            count = static_cast<std::size_t>(std::max(0, ny));
            self->consume_plot_points(state, count);
            fill_index_xs(count, xs);
            read_number_array(state, 2, count, ys, "plot bars value array", false, self, nan_tag);
        }

        if (!style.key_space.empty()) {
            style.key_space = self->resolve_key_space(style.key_space, "default");
        } else if (style.key.has_value() || !style.keys.empty()) {
            style.key_space = "default";
        }
    }

    if (!style.keys.empty() && style.keys.size() != count)
        luaL_error(state, "plot.bars 'keys' length must match bar count");

    const std::string_view label_sv(label, len);
    if (!self->draw.plot_open()) {
        self->guard.consume_widget(state);
        UiPlotOptions default_opts;
        if (self->active_backend->plot_begin(label_sv, default_opts)) {
            self->active_backend->plot_bars(label_sv, xs.data(), ys.data(), count, style);
            self->ingest_backend_mark_pick(style.selectable);
            self->active_backend->plot_finish();
        }
    } else {
        self->active_backend->plot_bars(label_sv, xs.data(), ys.data(), count, style);
        self->ingest_backend_mark_pick(style.selectable);
        register_plot_series_marks(self, xs, ys, count, style);
    }
    return 0;
}

int l_plot_shaded(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->before_ui_or_plot_call(state);
    std::size_t len = 0;
    const char* label = luaL_checklstring(state, 1, &len);
    luaL_checktype(state, 2, LUA_TTABLE);
    luaL_checktype(state, 3, LUA_TTABLE);

    bool has_y2_array = false;
    double yref = 0.0;
    UiPlotSpec style;

    if (lua_isnoneornil(state, 4)) {
        if (!lua_isnoneornil(state, 5))
            style = parse_plot_style(state, 5);
    } else if (lua_type(state, 4) == LUA_TNUMBER) {
        yref = lua_tonumber(state, 4);
        if (std::isnan(yref))
            luaL_error(state, "plot shaded reference y value must not be NaN");
        if (!lua_isnoneornil(state, 5))
            style = parse_plot_style(state, 5);
    } else if (lua_istable(state, 4)) {
        if (!lua_isnoneornil(state, 5)) {
            has_y2_array = true;
            style = parse_plot_style(state, 5);
        } else if (is_plot_style_table(state, 4)) {
            style = parse_plot_style(state, 4);
        } else {
            has_y2_array = true;
        }
    } else {
        luaL_error(state, "plot shaded argument 4 must be a number, number array, or plot style table");
    }

    const int nx = lua_objlen(state, 2);
    const int ny1 = lua_objlen(state, 3);
    int min_len = std::min(nx, ny1);
    if (has_y2_array)
        min_len = std::min(min_len, lua_objlen(state, 4));
    const std::size_t count = static_cast<std::size_t>(std::max(0, min_len));
    self->consume_plot_points(state, count);

    const std::string nan_tag = "plot.shaded(" + std::string(label, len) + ")";
    std::vector<double> xs;
    std::vector<double> ys1;
    std::vector<double> ys2;
    read_number_array(state, 2, count, xs, "plot shaded x array", false, self, nan_tag);
    read_number_array(state, 3, count, ys1, "plot shaded y1 array", false, self, nan_tag);
    if (has_y2_array)
        read_number_array(state, 4, count, ys2, "plot shaded y2 array", false, self, nan_tag);

    const double* ys2_ptr = has_y2_array ? ys2.data() : nullptr;
    const std::string_view label_sv(label, len);
    if (!self->draw.plot_open()) {
        self->guard.consume_widget(state);
        UiPlotOptions default_opts;
        if (self->active_backend->plot_begin(label_sv, default_opts)) {
            self->active_backend->plot_shaded(label_sv, xs.data(), ys1.data(), ys2_ptr, yref, count, style);
            self->active_backend->plot_finish();
        }
    } else {
        self->active_backend->plot_shaded(label_sv, xs.data(), ys1.data(), ys2_ptr, yref, count, style);
    }
    return 0;
}

int l_plot_inf_lines_impl(lua_State* state, bool horizontal) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->before_ui_or_plot_call(state);
    std::size_t len = 0;
    const char* label = luaL_checklstring(state, 1, &len);

    UiPlotSpec style;
    if (!lua_isnoneornil(state, 3))
        style = parse_plot_style(state, 3);

    const char* fn_name = horizontal ? "plot hline" : "plot vline";
    std::vector<double> coords;
    const int arg2_type = lua_type(state, 2);
    if (arg2_type == LUA_TNUMBER) {
        const double v = lua_tonumber(state, 2);
        if (!std::isfinite(v))
            luaL_error(state, "%s coordinate must be a finite number", fn_name);
        self->consume_plot_points(state, 1);
        coords.push_back(v);
    } else if (arg2_type == LUA_TTABLE) {
        const int n = lua_objlen(state, 2);
        const std::size_t count = static_cast<std::size_t>(std::max(0, n));
        self->consume_plot_points(state, count);
        const std::string nan_tag =
            std::string(horizontal ? "plot.hline(" : "plot.vline(") + std::string(label, len) + ")";
        read_number_array(
            state,
            2,
            count,
            coords,
            horizontal ? "plot hline coordinate array" : "plot vline coordinate array",
            /*require_finite=*/true,
            self,
            nan_tag);
    } else {
        luaL_error(state, "%s coordinates must be a finite number or number array", fn_name);
    }

    const std::string_view label_sv(label, len);
    if (!self->draw.plot_open()) {
        self->guard.consume_widget(state);
        UiPlotOptions default_opts;
        if (self->active_backend->plot_begin(label_sv, default_opts)) {
            self->active_backend->plot_inf_lines(label_sv, coords.data(), coords.size(), horizontal, style);
            self->active_backend->plot_finish();
        }
    } else {
        self->active_backend->plot_inf_lines(label_sv, coords.data(), coords.size(), horizontal, style);
    }
    return 0;
}

int l_plot_vline(lua_State* state) {
    return l_plot_inf_lines_impl(state, false);
}

int l_plot_hline(lua_State* state) {
    return l_plot_inf_lines_impl(state, true);
}

int check_pos_int(lua_State* state, double v, const char* what) {
    constexpr double kMaxInt = static_cast<double>(std::numeric_limits<int>::max());
    if (!std::isfinite(v) || std::floor(v) != v || v < 1.0 || v > kMaxInt)
        luaL_error(state, "%s must be a positive integer", what);
    return static_cast<int>(v);
}

int parse_plot_mouse_button(lua_State* state, int idx) {
    if (lua_isnoneornil(state, idx))
        return 0;
    const int t = lua_type(state, idx);
    if (t == LUA_TSTRING) {
        std::size_t len = 0;
        const char* s = lua_tolstring(state, idx, &len);
        const std::string_view sv(s, len);
        if (sv == "left")
            return 0;
        if (sv == "right")
            return 1;
        if (sv == "middle")
            return 2;
        const std::string bad(sv);
        luaL_error(
            state,
            "unknown plot mouse button '%s' (expected 'left', 'right', 'middle', or 0..2)",
            bad.c_str());
    }
    if (t == LUA_TNUMBER) {
        const double v = lua_tonumber(state, idx);
        if (!std::isfinite(v) || std::floor(v) != v || v < 0.0 || v > 2.0)
            luaL_error(state, "plot mouse button number must be 0, 1, or 2");
        return static_cast<int>(v);
    }
    luaL_error(state, "plot mouse button must be 'left', 'right', 'middle', 0..2, or nil");
    return 0;
}

int parse_plot_drag_id(lua_State* state, int idx) {
    const int t = lua_type(state, idx);
    if (t == LUA_TNUMBER) {
        const double v = lua_tonumber(state, idx);
        if (!std::isfinite(v))
            luaL_error(state, "plot drag tool id must be a finite number or string");
        constexpr double kMinInt = static_cast<double>(std::numeric_limits<int>::min());
        constexpr double kMaxInt = static_cast<double>(std::numeric_limits<int>::max());
        const double clamped = std::max(kMinInt, std::min(kMaxInt, std::trunc(v)));
        return static_cast<int>(clamped);
    }
    if (t == LUA_TSTRING) {
        std::size_t len = 0;
        const char* s = lua_tolstring(state, idx, &len);
        std::uint32_t h = 2166136261u;
        for (std::size_t i = 0; i < len; ++i) {
            h ^= static_cast<unsigned char>(s[i]);
            h *= 16777619u;
        }
        return static_cast<int>(h);
    }
    luaL_error(state, "plot drag tool id must be a finite number or string");
    return 0;
}

UiPlotDragOptions parse_plot_drag_opts(lua_State* state, int idx) {
    UiPlotDragOptions opts;
    if (lua_isnoneornil(state, idx))
        return opts;
    luaL_checktype(state, idx, LUA_TTABLE);
    const int abs_idx = lua_absindex(state, idx);

    lua_pushstring(state, "color");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum || !std::isfinite(v))
            luaL_error(state, "plot drag option 'color' must be a finite number");
        opts.color = double_to_color_u32(v);
    } else {
        lua_pop(state, 1);
    }

    auto read_pos_float = [&](const char* key, float& target) {
        lua_pushstring(state, key);
        lua_rawget(state, abs_idx);
        if (!lua_isnil(state, -1)) {
            int isnum = 0;
            const double v = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum || !std::isfinite(v) || v <= 0.0)
                luaL_error(state, "plot drag option '%s' must be a finite positive number", key);
            target = static_cast<float>(v);
            return;
        }
        lua_pop(state, 1);
    };

    auto read_bool = [&](const char* key, bool& target) {
        lua_pushstring(state, key);
        lua_rawget(state, abs_idx);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TBOOLEAN) {
                lua_pop(state, 1);
                luaL_error(state, "plot drag option '%s' must be a boolean", key);
            }
            target = (lua_toboolean(state, -1) != 0);
        }
        lua_pop(state, 1);
    };

    read_pos_float("thickness", opts.thickness);
    read_pos_float("size", opts.size);
    read_bool("no_fit", opts.no_fit);
    read_bool("no_inputs", opts.no_inputs);
    read_bool("delayed", opts.delayed);
    return opts;
}

UiHeatmapOptions parse_heatmap_opts(lua_State* state, int idx) {
    UiHeatmapOptions opts;
    if (lua_isnoneornil(state, idx))
        return opts;
    luaL_checktype(state, idx, LUA_TTABLE);
    const int abs_idx = lua_absindex(state, idx);

    lua_pushstring(state, "colormap");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TSTRING) {
            lua_pop(state, 1);
            luaL_error(state, "plot.heatmap option 'colormap' must be a string");
        }
        std::size_t clen = 0;
        const char* cs = lua_tolstring(state, -1, &clen);
        opts.colormap.assign(cs, clen);
    }
    lua_pop(state, 1);

    if (lookup_ui_colormap_lut(opts.colormap) == nullptr)
        luaL_error(state, "unknown colormap '%s'. Valid names: %s", opts.colormap.c_str(), ui_colormap_names_text());

    bool has_scale_min = false;
    bool has_scale_max = false;
    auto read_double = [&](const char* key, double& target, bool& flag) {
        lua_pushstring(state, key);
        lua_rawget(state, abs_idx);
        if (!lua_isnil(state, -1)) {
            int isnum = 0;
            const double v = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum || !std::isfinite(v))
                luaL_error(state, "plot.heatmap option '%s' must be a finite number", key);
            target = v;
            flag = true;
            return;
        }
        lua_pop(state, 1);
    };

    auto read_opt_double = [&](const char* key, std::optional<double>& target) {
        lua_pushstring(state, key);
        lua_rawget(state, abs_idx);
        if (!lua_isnil(state, -1)) {
            int isnum = 0;
            const double v = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum || !std::isfinite(v))
                luaL_error(state, "plot.heatmap option '%s' must be a finite number", key);
            target = v;
            return;
        }
        lua_pop(state, 1);
    };

    read_double("scale_min", opts.scale_min, has_scale_min);
    read_double("scale_max", opts.scale_max, has_scale_max);
    read_opt_double("min", opts.min_val);
    read_opt_double("max", opts.max_val);
    if (!opts.min_val.has_value() && !opts.max_val.has_value() &&
        (has_scale_min || has_scale_max) &&
        !(opts.scale_min == 0.0 && opts.scale_max == 0.0)) {
        if (has_scale_min)
            opts.min_val = opts.scale_min;
        if (has_scale_max)
            opts.max_val = opts.scale_max;
    } else if (opts.min_val.has_value() && !has_scale_min && opts.max_val.has_value() && !has_scale_max) {
        opts.scale_min = *opts.min_val;
        opts.scale_max = *opts.max_val;
    }
    read_opt_double("x_min", opts.x_min);
    read_opt_double("x_max", opts.x_max);
    read_opt_double("y_min", opts.y_min);
    read_opt_double("y_max", opts.y_max);

    lua_pushstring(state, "label_format");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TSTRING) {
            lua_pop(state, 1);
            luaL_error(state, "plot.heatmap option 'label_format' must be a string");
        }
        std::size_t flen = 0;
        const char* fs = lua_tolstring(state, -1, &flen);
        const std::string_view fv(fs, flen);
        if (!fv.empty() && !validate_ui_numeric_format(fv)) {
            lua_pop(state, 1);
            luaL_error(state, "plot.heatmap label_format must be a simple float format such as '%%.2f'");
        }
        opts.label_format.assign(fv.data(), fv.size());
    }
    lua_pop(state, 1);

    lua_pushstring(state, "col_major");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TBOOLEAN) {
            lua_pop(state, 1);
            luaL_error(state, "plot.heatmap option 'col_major' must be a boolean");
        }
        opts.col_major = (lua_toboolean(state, -1) != 0);
    }
    lua_pop(state, 1);

    lua_pushstring(state, "selectable");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TBOOLEAN) {
            lua_pop(state, 1);
            luaL_error(state, "plot.heatmap option 'selectable' must be a boolean");
        }
        opts.selectable = (lua_toboolean(state, -1) != 0);
    }
    lua_pop(state, 1);

    lua_pushstring(state, "key_space");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TSTRING) {
            lua_pop(state, 1);
            luaL_error(state, "plot.heatmap option 'key_space' must be a string");
        }
        std::size_t slen = 0;
        const char* s = lua_tolstring(state, -1, &slen);
        opts.key_space.assign(s, slen);
    }
    lua_pop(state, 1);

    lua_pushstring(state, "auto_highlight");
    lua_rawget(state, abs_idx);
    if (!lua_isnil(state, -1)) {
        if (lua_type(state, -1) != LUA_TBOOLEAN) {
            lua_pop(state, 1);
            luaL_error(state, "plot.heatmap option 'auto_highlight' must be a boolean");
        }
        opts.auto_highlight = (lua_toboolean(state, -1) != 0);
    }
    lua_pop(state, 1);

    return opts;
}

int l_plot_heatmap(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->before_ui_or_plot_call(state);

    std::size_t len = 0;
    const char* label = luaL_checklstring(state, 1, &len);

    if (lua_type(state, 2) == LUA_TSTRING) {
        std::size_t slot_len = 0;
        const char* slot_raw = lua_tolstring(state, 2, &slot_len);
        const std::string_view slot(slot_raw, slot_len);
        UiHeatmapOptions opts = parse_heatmap_opts(state, 3);

        UiRawSource raw;
        self->active_backend->area_link_read(UiLinkReadKind::source, slot);
        if (!resolve_ui_raw_source(*self->active_input, slot, &raw)) {
            self->record_missing_source(std::string(slot));
            return 0;
        }
        bool has_zero = raw.shape.empty() || raw.byte_len == 0;
        for (std::int64_t d : raw.shape) {
            if (d <= 0)
                has_zero = true;
        }
        if (has_zero) {
            self->record_empty_source(std::string(slot));
            return 0;
        }

        int img_w = 0;
        int img_h = 0;
        int channels = 1;
        bool chw = false;
        self->source_image_dims(state, raw, true, &img_w, &img_h, &channels, &chw, "plot.heatmap");

        if (raw.source_id.empty())
            raw.source_id = self->resolve_key_space(slot, slot);

        UiSourceImageRequest req;
        req.source = std::move(raw);
        req.colormap = opts.colormap;
        req.min_val = opts.min_val;
        req.max_val = opts.max_val;
        req.col_major = opts.col_major;
        req.border = false;
        req.selectable = opts.selectable;
        req.key_space = self->resolve_key_space(opts.key_space, req.source.source_id);
        req.auto_highlight = opts.auto_highlight;

        const std::string_view label_sv(label, len);
        UiSourceMarkPick mark_pick;
        if (!self->draw.plot_open()) {
            self->guard.consume_widget(state);
            UiPlotOptions default_opts;
            default_opts.x_min = opts.x_min.value_or(0.0);
            default_opts.x_max = opts.x_max.value_or(static_cast<double>(img_w));
            default_opts.y_min = opts.y_min.value_or(0.0);
            default_opts.y_max = opts.y_max.value_or(static_cast<double>(img_h));
            if (self->active_backend->plot_begin(label_sv, default_opts)) {
                mark_pick = self->active_backend->plot_heatmap_source(label_sv, req, opts);
                self->active_backend->plot_finish();
            }
        } else {
            mark_pick = self->active_backend->plot_heatmap_source(label_sv, req, opts);
        }
        self->ingest_mark_pick(mark_pick, req.selectable);
        return 0;
    }

    luaL_checktype(state, 2, LUA_TTABLE);

    int rows = 0;
    int cols = 0;
    int values_idx = 2;
    int opts_idx = 3;
    bool pushed_values = false;

    if (lua_type(state, 3) == LUA_TNUMBER) {
        // Array overload: plot.heatmap(label, values, rows, cols, opts?)
        rows = check_pos_int(state, luaL_checknumber(state, 3), "plot.heatmap rows");
        cols = check_pos_int(state, luaL_checknumber(state, 4), "plot.heatmap cols");
        values_idx = 2;
        opts_idx = 5;
    } else {
        // TensorData overload: plot.heatmap(label, tensor, opts?)
        lua_pushstring(state, "shape");
        lua_rawget(state, 2);
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "plot.heatmap tensor must have a 'shape' table");
        }
        const int shape_idx = lua_absindex(state, -1);
        const int ndim = lua_objlen(state, shape_idx);
        if (ndim != 2 && ndim != 3) {
            lua_pop(state, 1);
            luaL_error(
                state,
                "plot.heatmap tensor shape must be 2-D {rows, cols} or 3-D {1, rows, cols} / {rows, cols, 1}");
        }
        int dims[3] = {0, 0, 0};
        for (int i = 0; i < ndim; ++i) {
            lua_rawgeti(state, shape_idx, i + 1);
            int isnum = 0;
            const double dv = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum) {
                lua_pop(state, 1);
                luaL_error(state, "plot.heatmap tensor shape dimension %d must be a positive integer", i + 1);
            }
            dims[i] = check_pos_int(state, dv, "plot.heatmap tensor shape dimension");
        }
        lua_pop(state, 1);

        if (ndim == 2) {
            rows = dims[0];
            cols = dims[1];
        } else if (dims[0] == 1) {
            rows = dims[1];
            cols = dims[2];
        } else if (dims[2] == 1) {
            rows = dims[0];
            cols = dims[1];
        } else {
            luaL_error(
                state,
                "plot.heatmap 3-D tensor shape must be {1, rows, cols} or {rows, cols, 1}");
        }

        lua_pushstring(state, "values");
        lua_rawget(state, 2);
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "plot.heatmap tensor must have a 'values' table");
        }
        values_idx = lua_absindex(state, -1);
        pushed_values = true;
        opts_idx = 3;
    }

    UiHeatmapOptions opts = parse_heatmap_opts(state, opts_idx);

    const std::size_t urows = static_cast<std::size_t>(rows);
    const std::size_t ucols = static_cast<std::size_t>(cols);
    const std::size_t cells =
        (ucols != 0 && urows > std::numeric_limits<std::size_t>::max() / ucols)
            ? std::numeric_limits<std::size_t>::max()
            : (urows * ucols);

    self->guard.consume_heatmap_cells(state, cells);
    self->consume_plot_points(state, cells);
    self->reserve_heatmap_labels(state, opts, cells);

    const int avail = lua_objlen(state, values_idx);
    if (avail < 0 || static_cast<std::size_t>(avail) < cells) {
        luaL_error(
            state,
            "plot.heatmap values array must contain at least %zu elements (got %d)",
            cells,
            avail);
    }

    const std::string nan_tag = "plot.heatmap(" + std::string(label, len) + ")";
    std::vector<double> values;
    read_number_array(state, values_idx, cells, values, "plot.heatmap values", false, self, nan_tag);
    if (pushed_values)
        lua_pop(state, 1);

    const double x_min = opts.x_min.value_or(0.0);
    const double x_max = opts.x_max.value_or(static_cast<double>(cols));
    const double y_min = opts.y_min.value_or(0.0);
    const double y_max = opts.y_max.value_or(static_cast<double>(rows));
    opts.x_min = x_min;
    opts.x_max = x_max;
    opts.y_min = y_min;
    opts.y_max = y_max;

    const std::string_view label_sv(label, len);
    if (!self->draw.plot_open()) {
        self->guard.consume_widget(state);
        UiPlotOptions default_opts;
        default_opts.x_min = x_min;
        default_opts.x_max = x_max;
        default_opts.y_min = y_min;
        default_opts.y_max = y_max;
        if (self->active_backend->plot_begin(label_sv, default_opts)) {
            self->active_backend->plot_heatmap(label_sv, values.data(), rows, cols, opts);
            self->active_backend->plot_finish();
        }
    } else {
        self->active_backend->plot_heatmap(label_sv, values.data(), rows, cols, opts);
    }
    return 0;
}

int l_plot_hovered(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    const bool hovered = self->draw.plot_open() ? self->active_backend->plot_hovered() : false;
    lua_pushboolean(state, hovered ? 1 : 0);
    return 1;
}

int l_plot_mouse_pos(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    const std::pair<double, double> pos =
        self->draw.plot_open() ? self->active_backend->plot_mouse_pos() : std::pair<double, double>{0.0, 0.0};
    lua_pushnumber(state, pos.first);
    lua_pushnumber(state, pos.second);
    return 2;
}

int l_plot_clicked(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    const int btn = parse_plot_mouse_button(state, 1);
    const std::tuple<bool, double, double> res = self->draw.plot_open()
        ? self->active_backend->plot_clicked(btn)
        : std::tuple<bool, double, double>{false, 0.0, 0.0};
    lua_pushboolean(state, std::get<0>(res) ? 1 : 0);
    lua_pushnumber(state, std::get<1>(res));
    lua_pushnumber(state, std::get<2>(res));
    return 3;
}

int l_plot_double_clicked(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    const int btn = parse_plot_mouse_button(state, 1);
    const std::tuple<bool, double, double> res = self->draw.plot_open()
        ? self->active_backend->plot_double_clicked(btn)
        : std::tuple<bool, double, double>{false, 0.0, 0.0};
    lua_pushboolean(state, std::get<0>(res) ? 1 : 0);
    lua_pushnumber(state, std::get<1>(res));
    lua_pushnumber(state, std::get<2>(res));
    return 3;
}

int l_plot_drag_line_x(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    if (!self->draw.plot_open())
        luaL_error(state, "plot.drag_line_x must be called inside plot.begin/plot.finish");
    self->guard.consume_widget(state);

    const int id = parse_plot_drag_id(state, 1);
    const double x = check_finite_number(state, 2, "plot drag_line_x coordinate");
    const UiPlotDragOptions opts = parse_plot_drag_opts(state, 3);

    const auto [next_x, changed] = self->active_backend->plot_drag_line_x(id, x, opts);
    lua_pushnumber(state, next_x);
    lua_pushboolean(state, changed ? 1 : 0);
    return 2;
}

int l_plot_drag_line_y(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    if (!self->draw.plot_open())
        luaL_error(state, "plot.drag_line_y must be called inside plot.begin/plot.finish");
    self->guard.consume_widget(state);

    const int id = parse_plot_drag_id(state, 1);
    const double y = check_finite_number(state, 2, "plot drag_line_y coordinate");
    const UiPlotDragOptions opts = parse_plot_drag_opts(state, 3);

    const auto [next_y, changed] = self->active_backend->plot_drag_line_y(id, y, opts);
    lua_pushnumber(state, next_y);
    lua_pushboolean(state, changed ? 1 : 0);
    return 2;
}

int l_plot_drag_point(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    if (!self->draw.plot_open())
        luaL_error(state, "plot.drag_point must be called inside plot.begin/plot.finish");
    self->guard.consume_widget(state);

    const int id = parse_plot_drag_id(state, 1);
    const double x = check_finite_number(state, 2, "plot drag_point x");
    const double y = check_finite_number(state, 3, "plot drag_point y");
    const UiPlotDragOptions opts = parse_plot_drag_opts(state, 4);

    const auto [next_x, next_y, changed] = self->active_backend->plot_drag_point(id, x, y, opts);
    lua_pushnumber(state, next_x);
    lua_pushnumber(state, next_y);
    lua_pushboolean(state, changed ? 1 : 0);
    return 3;
}

int l_plot_drag_rect(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    if (!self->draw.plot_open())
        luaL_error(state, "plot.drag_rect must be called inside plot.begin/plot.finish");
    self->guard.consume_widget(state);

    const int id = parse_plot_drag_id(state, 1);
    const double x1 = check_finite_number(state, 2, "plot drag_rect x1");
    const double y1 = check_finite_number(state, 3, "plot drag_rect y1");
    const double x2 = check_finite_number(state, 4, "plot drag_rect x2");
    const double y2 = check_finite_number(state, 5, "plot drag_rect y2");
    const UiPlotDragOptions opts = parse_plot_drag_opts(state, 6);

    const auto [nx1, ny1, nx2, ny2, changed] =
        self->active_backend->plot_drag_rect(id, x1, y1, x2, y2, opts);
    lua_pushnumber(state, nx1);
    lua_pushnumber(state, ny1);
    lua_pushnumber(state, nx2);
    lua_pushnumber(state, ny2);
    lua_pushboolean(state, changed ? 1 : 0);
    return 5;
}

int l_plot_plot_to_pixels(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    const double x = check_finite_number(state, 1, "plot plot_to_pixels x");
    const double y = check_finite_number(state, 2, "plot plot_to_pixels y");
    const std::pair<float, float> px = self->draw.plot_open()
        ? self->active_backend->plot_to_pixels(x, y)
        : std::pair<float, float>{0.0f, 0.0f};
    lua_pushnumber(state, static_cast<double>(px.first));
    lua_pushnumber(state, static_cast<double>(px.second));
    return 2;
}

int l_plot_pixels_to_plot(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    const float px = static_cast<float>(check_finite_number(state, 1, "plot pixels_to_plot px"));
    const float py = static_cast<float>(check_finite_number(state, 2, "plot pixels_to_plot py"));
    const std::pair<double, double> pt = self->draw.plot_open()
        ? self->active_backend->pixels_to_plot(px, py)
        : std::pair<double, double>{0.0, 0.0};
    lua_pushnumber(state, pt.first);
    lua_pushnumber(state, pt.second);
    return 2;
}

int l_plot_limits(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    const UiPlotLimits lim = self->draw.plot_open() ? self->active_backend->plot_limits() : UiPlotLimits{};

    lua_createtable(state, 0, 4);
    lua_pushnumber(state, lim.x_min);
    lua_setfield(state, -2, "x_min");
    lua_pushnumber(state, lim.x_max);
    lua_setfield(state, -2, "x_max");
    lua_pushnumber(state, lim.y_min);
    lua_setfield(state, -2, "y_min");
    lua_pushnumber(state, lim.y_max);
    lua_setfield(state, -2, "y_max");
    lua_setreadonly(state, -1, 1);
    return 1;
}

void require_plot_draw(lua_State* state, UiVm::Impl* self, const char* fn_name) {
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    if (!self->draw.plot_open())
        luaL_error(state, "plot.%s must be called inside plot.begin/plot.finish", fn_name);
    self->guard.consume_canvas_primitives(state, 1);
}

int l_plot_draw_line(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_plot_draw(state, self, "draw_line");

    const float x1 = static_cast<float>(check_finite_number(state, 1, "plot draw_line x1"));
    const float y1 = static_cast<float>(check_finite_number(state, 2, "plot draw_line y1"));
    const float x2 = static_cast<float>(check_finite_number(state, 3, "plot draw_line x2"));
    const float y2 = static_cast<float>(check_finite_number(state, 4, "plot draw_line y2"));
    const std::uint32_t color = check_color_u32(state, 5);
    const float thickness =
        std::max(0.0f, static_cast<float>(opt_finite_number(state, 6, 1.0, "plot draw_line thickness")));

    self->active_backend->plot_draw_line(x1, y1, x2, y2, color, thickness);
    return 0;
}

int l_plot_draw_rect(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_plot_draw(state, self, "draw_rect");

    const float x = static_cast<float>(check_finite_number(state, 1, "plot draw_rect x"));
    const float y = static_cast<float>(check_finite_number(state, 2, "plot draw_rect y"));
    const float w = static_cast<float>(check_finite_number(state, 3, "plot draw_rect w"));
    const float h = static_cast<float>(check_finite_number(state, 4, "plot draw_rect h"));
    const std::uint32_t color = check_color_u32(state, 5);
    const float thickness =
        std::max(0.0f, static_cast<float>(opt_finite_number(state, 6, 1.0, "plot draw_rect thickness")));

    self->active_backend->plot_draw_rect(x, y, w, h, color, thickness);
    return 0;
}

int l_plot_draw_rect_filled(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_plot_draw(state, self, "draw_rect_filled");

    const float x = static_cast<float>(check_finite_number(state, 1, "plot draw_rect_filled x"));
    const float y = static_cast<float>(check_finite_number(state, 2, "plot draw_rect_filled y"));
    const float w = static_cast<float>(check_finite_number(state, 3, "plot draw_rect_filled w"));
    const float h = static_cast<float>(check_finite_number(state, 4, "plot draw_rect_filled h"));
    const std::uint32_t color = check_color_u32(state, 5);

    self->active_backend->plot_draw_rect_filled(x, y, w, h, color);
    return 0;
}

int l_plot_draw_circle(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_plot_draw(state, self, "draw_circle");

    const float cx = static_cast<float>(check_finite_number(state, 1, "plot draw_circle cx"));
    const float cy = static_cast<float>(check_finite_number(state, 2, "plot draw_circle cy"));
    const float r = static_cast<float>(check_finite_number(state, 3, "plot draw_circle r"));
    const std::uint32_t color = check_color_u32(state, 4);
    const float thickness =
        std::max(0.0f, static_cast<float>(opt_finite_number(state, 5, 1.0, "plot draw_circle thickness")));

    self->active_backend->plot_draw_circle(cx, cy, r, color, thickness);
    return 0;
}

int l_plot_draw_circle_filled(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_plot_draw(state, self, "draw_circle_filled");

    const float cx = static_cast<float>(check_finite_number(state, 1, "plot draw_circle_filled cx"));
    const float cy = static_cast<float>(check_finite_number(state, 2, "plot draw_circle_filled cy"));
    const float r = static_cast<float>(check_finite_number(state, 3, "plot draw_circle_filled r"));
    const std::uint32_t color = check_color_u32(state, 4);

    self->active_backend->plot_draw_circle_filled(cx, cy, r, color);
    return 0;
}

int l_plot_draw_text(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    require_plot_draw(state, self, "draw_text");

    const float x = static_cast<float>(check_finite_number(state, 1, "plot draw_text x"));
    const float y = static_cast<float>(check_finite_number(state, 2, "plot draw_text y"));
    std::size_t len = 0;
    const char* text = luaL_checklstring(state, 3, &len);
    const std::uint32_t color = check_color_u32(state, 4);

    bool mono = false;
    if (!lua_isnoneornil(state, 5)) {
        luaL_checktype(state, 5, LUA_TBOOLEAN);
        mono = (lua_toboolean(state, 5) != 0);
    }

    self->active_backend->plot_draw_text(x, y, std::string_view(text, len), color, mono);
    return 0;
}

int l_plot_finish(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->require_outside_explicit_canvas(state);
    if (self->draw.plot_open()) {
        self->draw.stage_hit(*self->active_backend, self->gestures);
        self->active_backend->plot_finish();
        self->draw.end();
        self->path.reset();
    }
    return 0;
}

}  // namespace

void register_plot_library(lua_State* L) {
    static const luaL_Reg kPlotFuncs[] = {
        {"begin", &l_plot_begin},
        {"line", &l_plot_line},
        {"scatter", &l_plot_scatter},
        {"scatter3d", &l_plot_scatter3d},
        {"bars", &l_plot_bars},
        {"shaded", &l_plot_shaded},
        {"vline", &l_plot_vline},
        {"hline", &l_plot_hline},
        {"heatmap", &l_plot_heatmap},
        {"hovered", &l_plot_hovered},
        {"mouse_pos", &l_plot_mouse_pos},
        {"clicked", &l_plot_clicked},
        {"double_clicked", &l_plot_double_clicked},
        {"drag_line_x", &l_plot_drag_line_x},
        {"drag_line_y", &l_plot_drag_line_y},
        {"drag_point", &l_plot_drag_point},
        {"drag_rect", &l_plot_drag_rect},
        {"plot_to_pixels", &l_plot_plot_to_pixels},
        {"pixels_to_plot", &l_plot_pixels_to_plot},
        {"limits", &l_plot_limits},
        {"draw_line", &l_plot_draw_line},
        {"draw_rect", &l_plot_draw_rect},
        {"draw_rect_filled", &l_plot_draw_rect_filled},
        {"draw_circle", &l_plot_draw_circle},
        {"draw_circle_filled", &l_plot_draw_circle_filled},
        {"draw_text", &l_plot_draw_text},
        {"finish", &l_plot_finish},
        {nullptr, nullptr},
    };
    register_table_funcs(L, "plot", kPlotFuncs);
}

}  // namespace caliper_ui
