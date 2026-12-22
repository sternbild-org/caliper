#pragma once
// The conversion of the text of a format 4 blueprint file into format 5, for the files of the
// repository (docs/development/blueprint-format-4.md, Conversion to Format 5).
//
// The reader converts a format 4 document in memory (format_4.h). This conversion changes the
// text of a file instead: it applies the edits of that conversion to the keys and values in
// place, so that the comments and the layout of the text stay. It then proves the result: the
// new text reads as format 5, gives the same blueprint as the reader gives for the old text, and
// converts again to the same bytes.
#include <string>
#include <vector>

namespace caliper_builder::blueprint {

struct TextConversion {
    std::string text;                   // the format 5 text, or the old text when nothing changed
    bool changed = false;               // false for a file in another format than 4
    std::vector<std::string> problems;  // why the text was not converted; empty when it was
};

// Converts the text of a TOML blueprint (`json_form` false) or of a JSON blueprint (true). A JSON
// file must be the indented text of its own tree, because JSON has no comments to keep.
TextConversion convert_text_from_format_4(const std::string& text, bool json_form);

}  // namespace caliper_builder::blueprint
