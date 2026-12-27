// A suspended draw keeps its cursor until the same VM resumes the draw.
#include "runtime/interface_engine/ui_cursor_library.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_limits.h"
#include "runtime/interface_engine/ui_vm_internal.h"

#include "lualib.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace caliper_ui {
namespace {

UiCursorWrite fold_working_cursor(const UiCursorInfo& cur) {
    UiCursorWrite out;
    out.kind = UiCursorWrite::Kind::set;
    out.live = cur.live;
    out.playing = cur.playing;
    out.speed = cur.speed;
    if (!cur.live && cur.has_history)
        out.step = cur.step;
    return out;
}

std::int64_t snap_cursor_step(const std::vector<std::int64_t>& steps, std::int64_t step) {
    if (steps.empty())
        return step;
    const auto hi = std::lower_bound(steps.begin(), steps.end(), step);
    if (hi == steps.end())
        return steps.back();
    if (*hi == step || hi == steps.begin())
        return *hi;
    const std::int64_t below = *(hi - 1);
    const std::uint64_t down = static_cast<std::uint64_t>(step) - static_cast<std::uint64_t>(below);
    const std::uint64_t up = static_cast<std::uint64_t>(*hi) - static_cast<std::uint64_t>(step);
    return down <= up ? below : *hi;
}

}  // namespace

void UiCursorLibrary::register_library(lua_State* state) {
    static const luaL_Reg kCursorFuncs[] = {
        {"get", &l_cursor_get},
        {"set", &l_cursor_set},
        {"step", &l_cursor_step},
        {"follow", &l_cursor_follow},
        {nullptr, nullptr},
    };
    register_table_funcs(state, "cursor", kCursorFuncs);
}

void UiCursorLibrary::reset() {
    *this = {};
}

void UiCursorLibrary::begin_frame(const UiCursorInfo& input, std::size_t step_limit) {
    working_cursor_ = input;
    area_cursor_ = fold_working_cursor(input);
    if (working_cursor_.steps.size() > step_limit) {
        const std::size_t drop = working_cursor_.steps.size() - step_limit;
        working_cursor_.steps.erase(
            working_cursor_.steps.begin(),
            working_cursor_.steps.begin() + static_cast<std::ptrdiff_t>(drop));
    }
}

void UiCursorLibrary::append_write(std::vector<UiCursorWrite>& writes) const {
    if (folded_write_)
        writes.push_back(*folded_write_);
}

void UiCursorLibrary::record_write(UiBackend& backend, UiCursorWrite write) {
    const auto current = fold_working_cursor(working_cursor_);
    if (current.step != area_cursor_.step || current.live != area_cursor_.live ||
        current.playing != area_cursor_.playing || current.speed != area_cursor_.speed)
        backend.area_link_write();
    area_cursor_ = current;
    // Keep a single delta for the host. A sequence needs the final absolute position.
    folded_write_ = folded_write_ ? current : std::move(write);
}

int UiCursorLibrary::l_cursor_get(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);
    self->active_backend->area_link_read(UiLinkReadKind::cursor);
    const UiCursorInfo& cur = self->cursor.working_cursor_;

    lua_createtable(state, 0, 8);
    lua_pushnumber(state, static_cast<double>(cur.step));
    lua_setfield(state, -2, "step");
    lua_pushnumber(state, static_cast<double>(cur.first));
    lua_setfield(state, -2, "first");
    lua_pushnumber(state, static_cast<double>(cur.latest));
    lua_setfield(state, -2, "latest");
    lua_pushboolean(state, cur.live ? 1 : 0);
    lua_setfield(state, -2, "live");
    lua_pushboolean(state, cur.playing ? 1 : 0);
    lua_setfield(state, -2, "playing");
    lua_pushnumber(state, cur.speed);
    lua_setfield(state, -2, "speed");
    lua_pushboolean(state, cur.has_history ? 1 : 0);
    lua_setfield(state, -2, "has_history");

    const std::size_t nsteps = std::min<std::size_t>(cur.steps.size(), self->limits.max_resource_elements);
    const std::size_t start = cur.steps.size() - nsteps;
    lua_createtable(state, static_cast<int>(nsteps), 0);
    for (std::size_t i = 0; i < nsteps; ++i) {
        lua_pushnumber(state, static_cast<double>(cur.steps[start + i]));
        lua_rawseti(state, -2, static_cast<int>(i) + 1);
    }
    lua_setreadonly(state, -1, 1);
    lua_setfield(state, -2, "steps");

    lua_setreadonly(state, -1, 1);
    return 1;
}

int UiCursorLibrary::l_cursor_set(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);

    UiCursorWrite w;
    w.kind = UiCursorWrite::Kind::set;

    const int t = lua_type(state, 1);
    if (t == LUA_TNUMBER) {
        const double d = lua_tonumber(state, 1);
        if (!std::isfinite(d) || std::fabs(d) > limits::kMaxSafeInt)
            luaL_argerror(state, 1, "cursor step must be a finite number");
        w.step = static_cast<std::int64_t>(std::llround(d));
        w.live = false;
        w.playing = false;
    } else if (t == LUA_TTABLE) {
        const int tbl = lua_absindex(state, 1);
        lua_pushnil(state);
        while (lua_next(state, tbl) != 0) {
            if (lua_type(state, -2) != LUA_TSTRING) {
                lua_pop(state, 2);
                luaL_error(state, "cursor.set options keys must be strings");
            }
            std::size_t klen = 0;
            const char* k = lua_tolstring(state, -2, &klen);
            const std::string_view key(k, klen);
            if (key == "step") {
                if (lua_type(state, -1) != LUA_TNUMBER) {
                    lua_pop(state, 2);
                    luaL_error(state, "cursor.set field 'step' must be a finite number");
                }
                const double d = lua_tonumber(state, -1);
                if (!std::isfinite(d) || std::fabs(d) > limits::kMaxSafeInt) {
                    lua_pop(state, 2);
                    luaL_error(state, "cursor.set field 'step' must be a finite number");
                }
                w.step = static_cast<std::int64_t>(std::llround(d));
            } else if (key == "live") {
                if (lua_type(state, -1) != LUA_TBOOLEAN) {
                    lua_pop(state, 2);
                    luaL_error(state, "cursor.set field 'live' must be a boolean");
                }
                w.live = (lua_toboolean(state, -1) != 0);
            } else if (key == "playing") {
                if (lua_type(state, -1) != LUA_TBOOLEAN) {
                    lua_pop(state, 2);
                    luaL_error(state, "cursor.set field 'playing' must be a boolean");
                }
                w.playing = (lua_toboolean(state, -1) != 0);
            } else if (key == "speed") {
                if (lua_type(state, -1) != LUA_TNUMBER) {
                    lua_pop(state, 2);
                    luaL_error(state, "cursor.set field 'speed' must be a finite positive number");
                }
                const double d = lua_tonumber(state, -1);
                if (!std::isfinite(d) || d <= 0.0) {
                    lua_pop(state, 2);
                    luaL_error(state, "cursor.set field 'speed' must be a finite positive number");
                }
                w.speed = d;
            } else {
                const std::string unknown(key);
                lua_pop(state, 2);
                luaL_error(state, "cursor.set unknown option '%s'", unknown.c_str());
            }
            lua_pop(state, 1);
        }
        if (w.step.has_value() && !w.live.has_value()) {
            w.live = false;
            if (!w.playing.has_value())
                w.playing = false;
        } else if (w.playing.value_or(false) && !w.live.has_value()) {
            w.live = false;
        }
        if (w.live.value_or(false))
            w.playing = false;
    } else {
        luaL_argerror(state, 1, "expected finite number or CursorSetOpts table");
    }

    if (!w.step && !w.live && !w.playing && !w.speed)
        return 0;

    UiCursorInfo& cur = self->cursor.working_cursor_;
    double next_speed = cur.speed;
    if (w.speed)
        next_speed = std::clamp(*w.speed, 0.1, 1000.0);
    bool want_live = cur.live;
    bool want_playing = cur.playing;
    if (w.step && !w.live.has_value()) {
        want_live = false;
        if (!w.playing.has_value())
            want_playing = false;
    } else if (w.playing && *w.playing && !w.live.has_value()) {
        want_live = false;
    }
    if (w.playing)
        want_playing = *w.playing;
    if (w.live)
        want_live = *w.live;
    if (want_live)
        want_playing = false;

    const bool holds_or_moves =
        w.step.has_value() || w.playing.has_value() || (w.live.has_value() && !*w.live);
    if (holds_or_moves && !want_live && !cur.has_history)
        return 0;

    cur.speed = next_speed;
    if (want_live) {
        cur.live = true;
        cur.playing = false;
        cur.step = cur.latest;
    } else {
        cur.live = false;
        cur.playing = want_playing;
        if (w.step)
            cur.step = snap_cursor_step(cur.steps, *w.step);
    }

    self->cursor.record_write(*self->active_backend, std::move(w));
    return 0;
}

int UiCursorLibrary::l_cursor_step(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);

    if (lua_type(state, 1) != LUA_TNUMBER)
        luaL_argerror(state, 1, "expected finite number");
    const double raw = lua_tonumber(state, 1);
    if (!std::isfinite(raw))
        luaL_argerror(state, 1, "cursor step delta must be a finite number");

    const std::int64_t d = static_cast<std::int64_t>(std::trunc(std::clamp(raw, -1000.0, 1000.0)));
    if (d == 0)
        return 0;

    UiCursorInfo& cur = self->cursor.working_cursor_;
    if (!cur.has_history || cur.steps.empty())
        return 0;

    const std::int64_t n = static_cast<std::int64_t>(cur.steps.size());
    std::int64_t target = 0;
    if (d < 0) {
        const std::int64_t lo = std::lower_bound(cur.steps.begin(), cur.steps.end(), cur.step) - cur.steps.begin();
        target = lo + d;
    } else {
        const std::int64_t up = std::upper_bound(cur.steps.begin(), cur.steps.end(), cur.step) - cur.steps.begin();
        target = up + d - 1;
    }
    target = std::clamp<std::int64_t>(target, 0, n - 1);
    cur.live = false;
    cur.playing = false;
    cur.step = cur.steps[static_cast<std::size_t>(target)];

    UiCursorWrite w;
    w.kind = UiCursorWrite::Kind::step_delta;
    w.delta = d;
    self->cursor.record_write(*self->active_backend, std::move(w));
    return 0;
}

int UiCursorLibrary::l_cursor_follow(lua_State* state) {
    UiVm::Impl* self = UiVm::Impl::from_state(state);
    self->require_frame(state);

    UiCursorInfo& cur = self->cursor.working_cursor_;
    cur.live = true;
    cur.playing = false;
    cur.step = cur.latest;

    UiCursorWrite w;
    w.kind = UiCursorWrite::Kind::set;
    w.live = true;
    w.playing = false;
    self->cursor.record_write(*self->active_backend, std::move(w));
    return 0;
}

}  // namespace caliper_ui
