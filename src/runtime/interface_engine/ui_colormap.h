// These functions map sample values and series indices to packed RGBA colors.
// Threads share immutable tables. The backend supplies theme overrides and handles unknown names.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace caliper_ui {

// Returns the 1-based Sternbild categorical series color matching BlueprintColorKey.
std::uint32_t evaluate_ui_series_color(std::size_t index_1based);

// Returns the 256-entry packed RGBA8 lookup table for a built-in colormap name,
// or nullptr when `name` is unknown.
const std::uint32_t* lookup_ui_colormap_lut(std::string_view name);

// Returns the built-in colormap id (0..15) matching caliper_gfx::cmap::builtin_lut,
// or -1 when `name` is unknown.
int lookup_ui_colormap_id(std::string_view name);
// Valid names for runtime diagnostics and the generated UI call card.
const char* ui_colormap_names_text();

// Evaluates any of the 16 built-in colormaps by name at t in [0, 1] without
// requiring Dear ImGui. Returns false when `name` is not one of the 16 names.
bool evaluate_ui_colormap(std::string_view name, double t, std::uint32_t* out_rgba);

}  // namespace caliper_ui
