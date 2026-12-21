// The compiler supplies a source position to the manifest validator.
// The test owns the piece and needs no VM state after the call.
#include "runtime/interface_engine/luau_checks.h"
#include <doctest/doctest.h>

TEST_CASE("ui_piece: a manifest preserves the compiler location for the editor") {
    namespace cp = caliper_builder::programs;
    caliper_builder::blueprint::Piece invalid;
    invalid.name = "slider_demo";
    invalid.version = 1;  // First revision of the fixture.
    invalid.ui.emplace();
    invalid.files["ui.luau"] = "--!strict\nlocal x: number = 'text'\nreturn {}\n";
    const auto error = cp::check_piece_manifest(invalid, &caliper_ui::luau_checks().check_source);
    CHECK(error.code == cp::kPieceUiTypeError);
    CHECK(error.where == "ui.luau");
    CHECK(error.line == 2);  // The type mismatch follows the strict directive.
    CHECK(error.column > 0);  // Verdict uses one-based source positions.
}
