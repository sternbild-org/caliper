// Check the destination range before a cast from a Luau number.
#include "runtime/interface_engine/ui_vm_args.h"

#include "runtime/interface_engine/ui_vm_internal.h"

#include "lualib.h"

#include <cmath>
#include <cstdint>
#include <limits>

namespace caliper_ui {

double check_finite_number(lua_State* state, int idx, const char* what, NanSource source) {
    const double v = luaL_checknumber(state, idx);
    if (!std::isfinite(v)) {
        if (source == NanSource::Record) {
            if (UiVm::Impl* self = UiVm::Impl::from_state(state))
                self->record_nan_source(what);
        }
        luaL_error(state, "%s must be a finite number", what);
    }
    return v;
}

double opt_finite_number(lua_State* state, int idx, double def, const char* what, NanSource source) {
    if (lua_isnoneornil(state, idx))
        return def;
    return check_finite_number(state, idx, what, source);
}

bool is_finite_float_double(double v) {
    if (!std::isfinite(v))
        return false;
    constexpr double kMaxFloat = static_cast<double>(std::numeric_limits<float>::max());
    if (std::fabs(v) > kMaxFloat)
        return false;
    return std::isfinite(static_cast<float>(v));
}

float check_finite_float(lua_State* state, int idx, const char* what) {
    const double v = luaL_checknumber(state, idx);
    if (!is_finite_float_double(v)) {
        if (UiVm::Impl* self = UiVm::Impl::from_state(state))
            self->record_nan_source(what);
        luaL_error(state, "%s must be a finite number in 32-bit float range", what);
    }
    return static_cast<float>(v);
}

float opt_finite_float(lua_State* state, int idx, float def, const char* what) {
    if (lua_isnoneornil(state, idx))
        return def;
    return check_finite_float(state, idx, what);
}

std::uint32_t double_to_color_u32(double d) {
    constexpr double kExactIntLimit = 4503599627370496.0;  // 2^52
    if (d <= -kExactIntLimit || d >= kExactIntLimit) {
        const double wrapped = std::fmod(d, 4294967296.0);
        return static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(wrapped))) & 0xffffffffull);
    }
    return static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(d))) & 0xffffffffull);
}

std::uint32_t check_color_u32(lua_State* state, int idx) {
    const double d = check_finite_number(state, idx, "color");
    return double_to_color_u32(d);
}

}  // namespace caliper_ui
