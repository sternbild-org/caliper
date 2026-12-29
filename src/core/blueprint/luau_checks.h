// Blueprint and session checks borrow source text and return owned results.
// A provider pairs the source and lint checks of one language implementation.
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

// A literal assertion on a state write. The blueprint supplies the destination scope.
struct LuauStateWrite {
    std::string id;
    std::string scope;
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
    std::vector<LuauStateWrite> scoped_writes;
};

struct LuauChecks {
    programs::LuauSourceCheck& check_source;
    LuauAnalysis (&analyze)(std::string_view source);
};

inline programs::Verdict check_manifest(const LuauChecks& checks, const blueprint::Piece& piece) {
    return programs::check_piece_manifest(piece, &checks.check_source);
}

}  // namespace caliper_builder
