#pragma once
// caliper_builder::text: the format language of bound texts
// (design/instrument-interface.md, section Bound Text).
//
//   text   = { literal | "{{" | "}}" | field }
//   field  = "{" name [ ":" format ] "}"
//   format = [ "," ] [ "." digits ] ( "d" | "f" | "e" | "g" | "%" | "s" ) | "si" [ "." digits ]
//
// The parser and formatter count Unicode code points. When the output
// exceeds its limit, the last character is an ellipsis. The language has
// no expressions. It needs no ImGui and no platform code, so that the
// browser's blueprint runtime can build it to WebAssembly.
//
// The functions are defined in src/core/text/bound_text.cpp. Nothing
// here throws.
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include <core/error.h>

namespace caliper_builder::text {

inline constexpr std::size_t kMaxFormatChars = 1024;
inline constexpr std::size_t kMaxFields = 16;
inline constexpr std::size_t kMaxOutputChars = 1024;
inline constexpr int kMaxPrecision = 20;

// One field of a parsed format.
struct FieldFormat {
    std::string name;
    bool grouping = false;       // ","
    int precision = -1;          // "." digits; -1 when absent
    char type = 's';             // 'd', 'f', 'e', 'g', '%', 's', or 'k' for "si"
};

// A parsed format: literal parts and fields, in order. parts[i] is a
// literal when fields_at[i] is -1, else the field fields[fields_at[i]].
struct ParsedText {
    std::vector<std::string> parts;
    std::vector<int> fields_at;
    std::vector<FieldFormat> fields;
};

// Parses `format` against the names of the fields table. blueprint.bad_format
// for an unknown name, an open or nested brace, a bad format or a format
// that exceeds the field or character limit.
Error parse_bound_text(std::string_view format, const std::vector<std::string>& field_names, ParsedText* out);

// Formats the values of the fields: a number with its format, a text with
// `s`, a dash for a null value, "?" for a format that does not fit the
// value's type, and the shape "[16]" for an array of more than one element.
std::string format_bound_text(const ParsedText& text, const std::map<std::string, nlohmann::json>& values);

}  // namespace caliper_builder::text
