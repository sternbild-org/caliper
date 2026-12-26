// Inline pixels and source images use the same option checks and colormap lookup.
#include "runtime/interface_engine/ui_image_raster.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_colormap.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_luau_value.h"
#include "runtime/interface_engine/ui_pick_value.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include "lua.h"
#include "lualib.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace caliper_ui {
namespace {

const std::uint32_t* read_image_options(
    lua_State* state, int opts_idx, const char* fn_name, UiImageOptions& opts) {
    if (!lua_isnoneornil(state, opts_idx)) {
        luaL_checktype(state, opts_idx, LUA_TTABLE);
        const int oidx = lua_absindex(state, opts_idx);

        auto read_opt_nonneg_float = [&](const char* key, float& target) {
            lua_pushstring(state, key);
            lua_rawget(state, oidx);
            if (!lua_isnil(state, -1)) {
                int isnum = 0;
                const double v = lua_tonumberx(state, -1, &isnum);
                lua_pop(state, 1);
                if (!isnum || !std::isfinite(v) || v < 0.0 ||
                    std::fabs(v) > static_cast<double>(std::numeric_limits<float>::max()) ||
                    !std::isfinite(static_cast<float>(v)))
                    luaL_error(state, "%s option '%s' must be a finite non-negative number", fn_name, key);
                target = static_cast<float>(v);
                return;
            }
            lua_pop(state, 1);
        };

        auto read_opt_double = [&](const char* key, std::optional<double>& target) {
            lua_pushstring(state, key);
            lua_rawget(state, oidx);
            if (!lua_isnil(state, -1)) {
                int isnum = 0;
                const double v = lua_tonumberx(state, -1, &isnum);
                lua_pop(state, 1);
                if (!isnum || !std::isfinite(v))
                    luaL_error(state, "%s option '%s' must be a finite number", fn_name, key);
                target = v;
                return;
            }
            lua_pop(state, 1);
        };

        read_opt_nonneg_float("width", opts.width);
        read_opt_nonneg_float("height", opts.height);
        read_opt_double("min", opts.min_val);
        read_opt_double("max", opts.max_val);

        lua_pushstring(state, "colormap");
        lua_rawget(state, oidx);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TSTRING) {
                lua_pop(state, 1);
                luaL_error(state, "%s option 'colormap' must be a string", fn_name);
            }
            std::size_t clen = 0;
            const char* cs = lua_tolstring(state, -1, &clen);
            opts.colormap.assign(cs, clen);
        }
        lua_pop(state, 1);

        lua_pushstring(state, "border");
        lua_rawget(state, oidx);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TBOOLEAN) {
                lua_pop(state, 1);
                luaL_error(state, "%s option 'border' must be a boolean", fn_name);
            }
            opts.border = (lua_toboolean(state, -1) != 0);
        }
        lua_pop(state, 1);

        lua_pushstring(state, "selectable");
        lua_rawget(state, oidx);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TBOOLEAN) {
                lua_pop(state, 1);
                luaL_error(state, "%s option 'selectable' must be a boolean", fn_name);
            }
            opts.selectable = (lua_toboolean(state, -1) != 0);
        }
        lua_pop(state, 1);

        lua_pushstring(state, "space");
        lua_rawget(state, oidx);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TSTRING) {
                lua_pop(state, 1);
                luaL_error(state, "%s option 'space' must be a string ('pixels', 'plot', or 'world')", fn_name);
            }
            std::size_t slen = 0;
            const char* ss = lua_tolstring(state, -1, &slen);
            const std::string space_str(ss, slen);
            lua_pop(state, 1);
            if (space_str == "pixels") {
                opts.space = UiCoordSpace::Pixels;
            } else if (space_str == "plot") {
                opts.space = UiCoordSpace::Plot;
            } else if (space_str == "world") {
                opts.space = UiCoordSpace::World;
            } else {
                luaL_error(
                    state,
                    "unknown %s option 'space' value '%s' (expected 'pixels', 'plot', or 'world')",
                    fn_name,
                    space_str.c_str());
            }
        } else {
            lua_pop(state, 1);
        }

        read_opt_double("z", opts.z);

        lua_pushstring(state, "key");
        lua_rawget(state, oidx);
        if (!lua_isnil(state, -1)) {
            UiPickKey pk;
            if (!parse_lua_pick_key(state, -1, &pk, fn_name)) {
                lua_pop(state, 1);
                luaL_error(state, "%s option 'key' must be a finite number or non-empty string", fn_name);
            }
            opts.key = std::move(pk);
        }
        lua_pop(state, 1);

        lua_pushstring(state, "key_space");
        lua_rawget(state, oidx);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TSTRING) {
                lua_pop(state, 1);
                luaL_error(state, "%s option 'key_space' must be a string", fn_name);
            }
            std::size_t klen = 0;
            const char* ks = lua_tolstring(state, -1, &klen);
            if (klen > limits::kInputTextBytesMax) {
                lua_pop(state, 1);
                luaL_error(state, "%s option 'key_space' exceeds maximum byte length", fn_name);
            }
            opts.key_space.assign(ks, klen);
        }
        lua_pop(state, 1);

        lua_pushstring(state, "auto_highlight");
        lua_rawget(state, oidx);
        if (!lua_isnil(state, -1)) {
            if (lua_type(state, -1) != LUA_TBOOLEAN) {
                lua_pop(state, 1);
                luaL_error(state, "%s option 'auto_highlight' must be a boolean", fn_name);
            }
            opts.auto_highlight = (lua_toboolean(state, -1) != 0);
        }
        lua_pop(state, 1);
    }

    const std::uint32_t* lut = lookup_ui_colormap_lut(opts.colormap);
    if (!lut)
        luaL_error(state, "unknown colormap '%s'. Valid names: %s", opts.colormap.c_str(), ui_colormap_names_text());
    return lut;
}

}  // namespace

UiImageOptions parse_ui_image_opts(
    lua_State* state,
    int opts_idx,
    const char* fn_name,
    const char* default_colormap) {
    UiImageOptions opts;
    opts.colormap = default_colormap ? std::string(default_colormap) : std::string("greys");
    read_image_options(state, opts_idx, fn_name, opts);
    return opts;
}

DecodedUiImage parse_and_rasterize_ui_image(
    lua_State* state,
    UiVm::Impl* self,
    int first_arg,
    const char* fn_name) {
    luaL_checktype(state, first_arg, LUA_TTABLE);
    const int arg_table = lua_absindex(state, first_arg);

    int img_w = 0;
    int img_h = 0;
    int channels = 1;
    bool chw = false;
    int values_idx = arg_table;
    int opts_idx = first_arg + 1;
    bool pushed_values = false;

    auto check_pos_dim = [&](double d, const char* dim_name) -> int {
        constexpr double kMaxInt = static_cast<double>(std::numeric_limits<int>::max());
        if (!std::isfinite(d) || std::floor(d) != d || d < 1.0 || d > kMaxInt)
            luaL_error(state, "%s %s must be a positive integer", fn_name, dim_name);
        return static_cast<int>(d);
    };

    if (lua_type(state, first_arg + 1) == LUA_TNUMBER) {
        img_w = check_pos_dim(luaL_checknumber(state, first_arg + 1), "width");
        img_h = check_pos_dim(luaL_checknumber(state, first_arg + 2), "height");
        channels = 1;
        chw = false;
        values_idx = arg_table;
        opts_idx = first_arg + 3;
    } else {
        lua_pushstring(state, "shape");
        lua_rawget(state, arg_table);
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "%s tensor must have a 'shape' table", fn_name);
        }
        const int shape_idx = lua_absindex(state, -1);
        const int ndim = lua_objlen(state, shape_idx);
        if (ndim != 2 && ndim != 3) {
            lua_pop(state, 1);
            luaL_error(state, "%s tensor shape must be 2-D or 3-D", fn_name);
        }
        int dims[3] = {0, 0, 0};
        for (int i = 0; i < ndim; ++i) {
            lua_rawgeti(state, shape_idx, i + 1);
            int isnum = 0;
            const double dv = lua_tonumberx(state, -1, &isnum);
            lua_pop(state, 1);
            if (!isnum) {
                lua_pop(state, 1);
                luaL_error(state, "%s tensor shape dimension %d must be a positive integer", fn_name, i + 1);
            }
            dims[i] = check_pos_dim(dv, "shape dimension");
        }
        lua_pop(state, 1);

        if (ndim == 2) {
            img_h = dims[0];
            img_w = dims[1];
            channels = 1;
            chw = false;
        } else {
            const int d0 = dims[0];
            const int d1 = dims[1];
            const int d2 = dims[2];
            if (d2 == 1) {
                img_h = d0;
                img_w = d1;
                channels = 1;
                chw = false;
            } else if (d0 == 1) {
                img_h = d1;
                img_w = d2;
                channels = 1;
                chw = false;
            } else if (d2 == 3 || d2 == 4) {
                img_h = d0;
                img_w = d1;
                channels = d2;
                chw = false;
            } else if (d0 == 3 || d0 == 4) {
                channels = d0;
                img_h = d1;
                img_w = d2;
                chw = true;
            } else {
                luaL_error(
                    state,
                    "%s tensor 3-D shape must be {H,W,1}, {1,H,W}, {H,W,3|4}, or {3|4,H,W}",
                    fn_name);
            }
        }

        lua_pushstring(state, "values");
        lua_rawget(state, arg_table);
        if (!lua_istable(state, -1)) {
            lua_pop(state, 1);
            luaL_error(state, "%s tensor must have a 'values' table", fn_name);
        }
        values_idx = lua_absindex(state, -1);
        pushed_values = true;
        opts_idx = first_arg + 1;
    }

    const std::size_t uw = static_cast<std::size_t>(img_w);
    const std::size_t uh = static_cast<std::size_t>(img_h);
    const std::size_t pixels =
        (uh != 0 && uw > std::numeric_limits<std::size_t>::max() / uh)
            ? std::numeric_limits<std::size_t>::max()
            : (uw * uh);
    self->consume_image_pixels(state, pixels);

    UiImageOptions opts;
    const std::uint32_t* lut = read_image_options(state, opts_idx, fn_name, opts);

    // Checked product: on wasm32 size_t has 32 bits, and a wrapped count would pass the length check below.
    const std::size_t uch = static_cast<std::size_t>(channels);
    if (uch == 0 || pixels > std::numeric_limits<std::size_t>::max() / uch)
        luaL_error(state, "%s image size overflows the element count", fn_name);
    const std::size_t total_elems = pixels * uch;
    const int avail_elems = lua_objlen(state, values_idx);
    if (avail_elems < 0 || static_cast<std::size_t>(avail_elems) < total_elems) {
        luaL_error(
            state,
            "%s values array must contain at least %zu elements (got %d)",
            fn_name,
            total_elems,
            avail_elems);
    }

    std::vector<double> raw(total_elems);
    bool image_has_nonfinite = false;
    for (std::size_t i = 0; i < total_elems; ++i) {
        lua_rawgeti(state, values_idx, static_cast<int>(i) + 1);
        int isnum = 0;
        const double v = lua_tonumberx(state, -1, &isnum);
        lua_pop(state, 1);
        if (!isnum)
            luaL_error(state, "%s values element %d must be a number", fn_name, static_cast<int>(i) + 1);
        if (!std::isfinite(v))
            image_has_nonfinite = true;
        raw[i] = v;
    }
    if (image_has_nonfinite && self)
        self->record_nan_source(std::string(fn_name));

    if (pushed_values)
        lua_pop(state, 1);

    DecodedUiImage out;
    out.width = img_w;
    out.height = img_h;
    out.opts = std::move(opts);
    out.rgba.resize(pixels);

    if (channels == 1) {
        double data_min = std::numeric_limits<double>::infinity();
        double data_max = -std::numeric_limits<double>::infinity();
        bool any_finite = false;
        if (!out.opts.min_val.has_value() || !out.opts.max_val.has_value()) {
            for (double v : raw) {
                if (std::isfinite(v)) {
                    any_finite = true;
                    if (v < data_min) data_min = v;
                    if (v > data_max) data_max = v;
                }
            }
        }
        const double lo = out.opts.min_val.value_or(any_finite ? data_min : 0.0);
        const double hi = out.opts.max_val.value_or(any_finite ? data_max : 1.0);
        const double span = hi - lo;
        for (std::size_t i = 0; i < pixels; ++i) {
            const double v = raw[i];
            double t = 0.0;
            if (std::isfinite(v)) {
                if (hi <= lo) {
                    t = (v > lo) ? 1.0 : 0.0;
                } else {
                    t = std::clamp((v - lo) / span, 0.0, 1.0);
                }
            }
            const int idx = std::clamp(static_cast<int>(t * 255.0 + 0.5), 0, 255);
            out.rgba[i] = lut[idx];
        }
    } else {
        const bool has_explicit_range = out.opts.min_val.has_value() && out.opts.max_val.has_value();
        bool unit_scale = false;
        if (!has_explicit_range) {
            double min_c = std::numeric_limits<double>::infinity();
            double max_c = -std::numeric_limits<double>::infinity();
            bool any_finite = false;
            for (double v : raw) {
                if (std::isfinite(v)) {
                    any_finite = true;
                    if (v < min_c) min_c = v;
                    if (v > max_c) max_c = v;
                }
            }
            unit_scale = any_finite && min_c >= 0.0 && max_c <= 1.0;
        }

        const double lo = has_explicit_range ? *out.opts.min_val : 0.0;
        const double hi = has_explicit_range ? *out.opts.max_val : 1.0;
        const double span = hi - lo;

        auto to_u8 = [&](double v) -> std::uint32_t {
            if (!std::isfinite(v))
                return 0u;
            double scaled = 0.0;
            if (has_explicit_range) {
                if (hi <= lo)
                    scaled = (v > lo) ? 255.0 : 0.0;
                else
                    scaled = ((v - lo) / span) * 255.0;
            } else if (unit_scale) {
                scaled = v * 255.0;
            } else {
                scaled = v;
            }
            if (scaled <= 0.0)
                return 0u;
            if (scaled >= 255.0)
                return 255u;
            return static_cast<std::uint32_t>(scaled + 0.5);
        };

        for (std::size_t i = 0; i < pixels; ++i) {
            double rv = 0.0;
            double gv = 0.0;
            double bv = 0.0;
            std::uint32_t a8 = 255u;
            if (chw) {
                rv = raw[i];
                gv = raw[pixels + i];
                bv = raw[2 * pixels + i];
                if (channels == 4)
                    a8 = to_u8(raw[3 * pixels + i]);
            } else {
                const std::size_t base = i * static_cast<std::size_t>(channels);
                rv = raw[base + 0];
                gv = raw[base + 1];
                bv = raw[base + 2];
                if (channels == 4)
                    a8 = to_u8(raw[base + 3]);
            }
            out.rgba[i] = to_u8(rv) | (to_u8(gv) << 8) | (to_u8(bv) << 16) | (a8 << 24);
        }
    }

    return out;
}

}  // namespace caliper_ui
