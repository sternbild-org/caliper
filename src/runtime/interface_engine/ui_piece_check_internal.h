// The checker borrows the parsed tree for the duration of the lint pass.
// The caller owns the result. The pass runs on the caller's thread and reports findings as data.
#pragma once

#include "runtime/interface_engine/ui_piece_check.h"

#include "Luau/Ast.h"

namespace caliper_ui {

UiPieceAnalysis analyze_ui_piece_ast(Luau::AstStatBlock* root);

}  // namespace caliper_ui
