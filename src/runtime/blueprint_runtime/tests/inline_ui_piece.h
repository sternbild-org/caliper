#pragma once
// A UI piece from Luau text, as a blueprint holds it inline.
#include <compute/programs/pieces.h>
#include <core/blueprint/format.h>

#include <string>
#include <utility>

namespace blueprint_test {

namespace blueprint = caliper_builder::blueprint;

inline blueprint::Piece make_inline_ui_piece(std::string name, std::string luau_src) {
    blueprint::Piece p;
    p.name = std::move(name);
    p.version = 1;
    p.description = "Inline UI piece test fixture";
    blueprint::Ui ui_spec;
    ui_spec.frame_ms = 8.0;
    p.ui = ui_spec;
    p.files["ui.luau"] = std::move(luau_src);
    p.hash = caliper_builder::programs::piece_hash(p);
    return p;
}

}  // namespace blueprint_test
