// The native session host supplies a Luau compiler. These checks use the
// command's own input and diagnostics, with no shared workspace or window.
#include "runtime/interface_engine/luau_checks.h"
#include "core/session/piece_commands.h"
#include "compute/programs/pieces.h"

#include <doctest/doctest.h>

TEST_CASE("piece.check locates a Luau type error in the editor") {
    const nlohmann::json piece = {
        {"name", "slider_demo"},
        {"ui", nlohmann::json::object()},
        {"files", {{"ui", "--!strict\nlocal x: number = 'text'\nreturn {}\n"}}},
    };
    const auto result = caliper_builder::check_piece_json(caliper_ui::luau_checks(), piece, false, nullptr);
    REQUIRE(result["ok"] == false);
    REQUIRE_FALSE(result["messages"].empty());
    const auto& error = result["messages"].front();
    CHECK(error["code"] == caliper_builder::programs::kPieceUiTypeError);
    CHECK(error["file"] == "ui.luau");
    CHECK(error["line"] == 2);  // The type mismatch follows the strict directive.
    CHECK(error["column"].get<int>() > 0);  // The editor uses one-based positions.
}
