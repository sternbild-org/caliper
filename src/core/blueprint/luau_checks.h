// Blueprint and session checks borrow source text and return owned results.
// The host registers one immutable provider before it starts worker threads.
#pragma once

#include "compute/programs/pieces.h"

#include <string>
#include <string_view>
#include <vector>

namespace caliper_builder {

struct LuauFinding {
    std::string code;
    std::string message;
    int line;
    int column;
};

struct LuauAnalysis {
    std::vector<LuauFinding> lint;
    bool has_geometric_view;
    bool has_continuous_gesture;
    bool reads_cursor;
    std::vector<std::string> slider_written_states;
    std::vector<std::string> state_keys_read_for_geometry;
    std::vector<std::string> state_keys_read;
};

struct LuauChecks {
    programs::LuauSourceCheck& check_source;
    LuauAnalysis (&analyze)(std::string_view source);
};

// A format-only build has no compiler. A host supplies both operations
// together because lint and type checks must use the same language.
void register_luau_checks(const LuauChecks& checks);
const LuauChecks* luau_checks();

inline programs::Verdict check_manifest(const blueprint::Piece& piece) {
    const auto* checks = luau_checks();
    return programs::check_piece_manifest(piece, checks ? &checks->check_source : nullptr);
}

}  // namespace caliper_builder
