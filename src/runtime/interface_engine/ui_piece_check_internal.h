// The checker borrows the parsed tree for the duration of the lint pass.
// The caller owns the result. The pass runs on the caller's thread and reports findings as data.
#pragma once

#include "runtime/interface_engine/ui_piece_check.h"

#include "Luau/Ast.h"
#include "Luau/Module.h"
#include "Luau/TypeArena.h"

#include <optional>
#include <vector>

namespace caliper_ui {

UiPieceAnalysis analyze_ui_piece_ast(Luau::AstStatBlock* root);

// The type that the type check recorded for a value.
std::optional<Luau::TypeId> value_type(const Luau::Module& module, const Luau::AstExpr* expr);

// Finds each key that a type of `definitions` does not declare, and each value of a different kind than its field.
// `module` is the result of the type check of `root`.
std::vector<UiLintFinding> find_invalid_options(Luau::AstStatBlock* root, const Luau::Module& module,
                                                const Luau::TypeArena& definitions);

}  // namespace caliper_ui
