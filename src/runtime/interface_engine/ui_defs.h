// The Luau type declarations of the functions, options and records that a piece can use.
// The strict check of a piece reads them. The text is ui_defs.d.luau, and the build
// writes the definition of the constant from it (luau_text.cmake). The text never
// changes, thus each thread can read it.
#pragma once

#include <string_view>

namespace caliper_ui {

extern const std::string_view kUiPieceDefinitions;

}  // namespace caliper_ui
