// Resolve the theme values that a piece reads from its host.
// The caller owns the look. These functions draw nothing and store no state.
// Any thread can call them. Missing look values use the design tokens.
#pragma once

#include "runtime/interface_engine/ui_backend.h"

#include <cstddef>
#include <cstdint>

namespace caliper_ui {

struct UiLookColors;

UiThemeTokens theme_tokens(const UiLookColors& look);
std::uint32_t theme_series_color(std::size_t index_1based);

}  // namespace caliper_ui
