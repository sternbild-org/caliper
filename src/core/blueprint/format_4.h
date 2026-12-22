#pragma once
// The reader of blueprint format 4: one conversion of a format 4 tree into a format 5 tree, as
// docs/development/blueprint-format-4.md (Conversion to Format 5) gives it. The blueprint reader
// calls it for a document with caliper_blueprint = 4, and the restore of a saved session state of
// version 1 calls it for the item arguments of the edit commands. Thus no other code reads format 4.
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/blueprint/blueprint.h>
#include <core/blueprint/format.h>

namespace caliper_builder::blueprint {

// The one earlier format that this reader converts. The format 4 reader refused each older format,
// thus no older document opens today.
inline constexpr std::int64_t kFormat4 = 4;

// A value that the conversion moved: its document path in the format 4 tree and in the format 5
// tree, for example "panel[0].primitive" and "panel[0].kind".
struct MovedValue {
    std::string from;
    std::string to;
};

struct Format4Conversion {
    std::vector<MovedValue> moved;
    std::vector<Diagnostic> diagnostics;  // blueprint.stage_replaced for each removed stage
};

// Changes a format 4 document into a format 5 document in place. The caller has checked that
// `document` is a table with caliper_blueprint = 4. The function reads only the tree: no clock,
// file, environment or locale. Thus the same document gives the same tree on each machine, and the
// format 5 writers give the same text. A key whose format 5 name the document already holds stays,
// and the format 5 decoder refuses it as an unknown key, as the format 4 decoder refused the other.
Format4Conversion convert_from_format_4(nlohmann::json& document);

// The same rules for one panel table or panel patch, and for one entity table, outside a document.
// The restore of a session state of version 1 calls them for the arguments of panel.create,
// panel.patch and entity.set. A value that is not a table stays as it is.
void convert_panel_from_format_4(nlohmann::json& panel);
void convert_entity_from_format_4(nlohmann::json& entity);

// Moves the positions of a parsed format 4 text to the paths of the converted tree, so that a
// diagnostic on a renamed key names the line of the format 4 key.
void move_positions(SourceMap& positions, const std::vector<MovedValue>& moved);

}  // namespace caliper_builder::blueprint
