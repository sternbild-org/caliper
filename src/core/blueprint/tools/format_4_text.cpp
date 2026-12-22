// The conversion of the text of a format 4 blueprint file (format_4_text.h).
#include "core/blueprint/tools/format_4_text.h"

#include <core/blueprint/format.h>
#include <core/blueprint/format_4.h>

#include <algorithm>
#include <map>
#include <optional>

#include <nlohmann/json.hpp>
#include <toml++/toml.hpp>

#include "core/blueprint/internal.h"

namespace caliper_builder::blueprint {

namespace {

using nlohmann::json;

// Where a value of the TOML text stands: its key, when a table holds it, and the value itself.
struct Spot {
    std::optional<toml::source_position> key;
    toml::source_position value;
};

// The tree of a TOML document as the conversion reads it, with the place of each value by its
// document path. The reader keeps more types, but the conversion reads only tables, arrays,
// strings and numbers, and the proof compares the results of the reader itself.
json tree(const toml::node& n, const std::string& path, std::map<std::string, Spot>& spots) {
    if (const toml::table* t = n.as_table()) {
        json out = json::object();
        for (auto&& [key, value] : *t) {
            const std::string k(key.str());
            const std::string p = detail::key_path(path, k);
            spots[p] = {key.source().begin, value.source().begin};
            out[k] = tree(value, p, spots);
        }
        return out;
    }
    if (const toml::array* a = n.as_array()) {
        json out = json::array();
        for (std::size_t i = 0; i < a->size(); ++i) {
            const std::string p = detail::index_path(path, i);
            spots[p] = {std::nullopt, (*a)[i].source().begin};
            out.push_back(tree((*a)[i], p, spots));
        }
        return out;
    }
    if (const auto* s = n.as_string()) return s->get();
    if (const auto* i = n.as_integer()) return i->get();
    if (const auto* f = n.as_floating_point()) return f->get();
    if (const auto* b = n.as_boolean()) return b->get();
    return nullptr;  // dates and times, which no conversion rule reads
}

// The value at a document path such as "layout.children[1].shares".
const json* at_path(const json& root, const std::string& path) {
    const json* v = &root;
    std::size_t i = 0;
    while (i < path.size() && v) {
        if (path[i] == '.') ++i;
        if (path[i] == '[') {
            const std::size_t close = path.find(']', i);
            const std::size_t index = std::stoul(path.substr(i + 1, close - i - 1));
            v = v->is_array() && index < v->size() ? &(*v)[index] : nullptr;
            i = close + 1;
        } else {
            const std::size_t end = path.find_first_of(".[", i);
            const std::string key = path.substr(i, end == std::string::npos ? std::string::npos : end - i);
            const auto it = v->is_object() ? v->find(key) : v->end();
            v = v->is_object() && it != v->end() ? &*it : nullptr;
            i = end == std::string::npos ? path.size() : end;
        }
    }
    return v;
}

// The byte offset of a position. toml++ counts the columns of a line in code points.
std::optional<std::size_t> offset(const std::string& text, const toml::source_position& at) {
    std::size_t i = 0;
    for (toml::source_index line = 1; line < at.line; ++line) {
        i = text.find('\n', i);
        if (i == std::string::npos) return std::nullopt;
        ++i;
    }
    for (toml::source_index column = 1; column < at.column; ++column) {
        if (i >= text.size() || text[i] == '\n') return std::nullopt;
        ++i;
        while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) ++i;
    }
    return i;
}

bool bare_key_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

// The end of the number that starts at `i`.
std::size_t number_end(const std::string& text, std::size_t i) {
    while (i < text.size() && (bare_key_char(text[i]) || text[i] == '.' || text[i] == '+')) ++i;
    return i;
}

std::string last_key(const std::string& path) { return path.substr(path.rfind('.') + 1); }

// A list of numbers in TOML, with the shortest text of each number.
std::string toml_list(const json& list) {
    std::string out = "[";
    for (std::size_t i = 0; i < list.size(); ++i) out += (i ? ", " : "") + list[i].dump();
    return out + "]";
}

struct Edit {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::string text;
};

// The edits of a TOML text: the version, each renamed key, and the value of each ratio. Empty
// for a text in another format than 4.
std::optional<std::vector<Edit>> toml_edits(const std::string& text, std::vector<std::string>& problems) {
    std::optional<toml::table> document;
#if TOML_EXCEPTIONS
    try {
        document = toml::parse(text);
    } catch (const toml::parse_error&) {
    }
#else
    if (toml::parse_result parsed = toml::parse(text)) document = std::move(parsed).table();
#endif
    if (!document) {
        problems.push_back("The text is not TOML.");
        return std::nullopt;
    }
    std::map<std::string, Spot> spots;
    json converted = tree(*document, "", spots);
    const auto version = converted.find("caliper_blueprint");
    if (version == converted.end() || !version->is_number_integer() || *version != kFormat4) return std::vector<Edit>{};
    const Format4Conversion conversion = convert_from_format_4(converted);
    for (const Diagnostic& d : conversion.diagnostics)
        problems.push_back(d.path + ": " + d.message + " This needs a change by hand.");
    if (!problems.empty()) return std::nullopt;

    std::vector<Edit> edits;
    const auto at = offset(text, spots.at("caliper_blueprint").value);
    if (!at) {
        problems.push_back("The version has no place in the text.");
        return std::nullopt;
    }
    edits.push_back({*at, number_end(text, *at), std::to_string(kFormatVersion)});
    for (const MovedValue& m : conversion.moved) {
        const Spot& spot = spots.at(m.from);
        const std::string from = last_key(m.from);
        const auto k = spot.key ? offset(text, *spot.key) : std::nullopt;
        std::size_t begin = k ? *k : text.size();
        if (begin < text.size() && (text[begin] == '"' || text[begin] == '\'')) ++begin;  // a quoted key keeps its quotes
        if (begin >= text.size() || text.compare(begin, from.size(), from) != 0 ||
            (begin + from.size() < text.size() && bare_key_char(text[begin + from.size()]))) {
            problems.push_back("The key of " + m.from + " is not where the TOML reader puts it. This needs a change by hand.");
            return std::nullopt;
        }
        edits.push_back({begin, begin + from.size(), last_key(m.to)});
        if (from == "ratio") {
            const auto v = offset(text, spot.value);
            const json* shares = at_path(converted, m.to);
            if (!v || !shares) {
                problems.push_back(m.from + " has no value in the text.");
                return std::nullopt;
            }
            edits.push_back({*v, number_end(text, *v), toml_list(*shares)});
        }
    }
    return edits;
}

std::string apply(std::string text, std::vector<Edit> edits, std::vector<std::string>& problems) {
    std::sort(edits.begin(), edits.end(), [](const Edit& a, const Edit& b) { return a.begin > b.begin; });
    for (std::size_t i = 0; i < edits.size(); ++i) {
        if (i && edits[i].end > edits[i - 1].begin) {
            problems.push_back("Two edits overlap in the text.");
            return text;
        }
        text.replace(edits[i].begin, edits[i].end - edits[i].begin, edits[i].text);
    }
    return text;
}

// The JSON text of a tree as the file writes it: indented by `indent` spaces, with a final line end.
std::string json_text(const json& tree, int indent) { return tree.dump(indent) + "\n"; }

// The proof of a converted text: it reads as format 5, it gives the blueprint that the reader
// gives for the old text, and a second conversion leaves it as it is.
void prove(const std::string& before, const std::string& after, bool json_form, std::vector<std::string>& problems) {
    const ParseResult old_read = json_form ? from_json_text(before) : parse_toml(before);
    const ParseResult new_read = json_form ? from_json_text(after) : parse_toml(after);
    if (!new_read.ok()) {
        problems.push_back("The new text does not read as format 5.");
        return;
    }
    if (!old_read.ok() || !(old_read.blueprint == new_read.blueprint) ||
        to_toml(old_read.blueprint) != to_toml(new_read.blueprint))
        problems.push_back("The new text reads as another blueprint than the old text.");
    const TextConversion again = convert_text_from_format_4(after, json_form);
    if (again.changed || !again.problems.empty()) problems.push_back("A second conversion changes the new text.");
}

}  // namespace

TextConversion convert_text_from_format_4(const std::string& text, bool json_form) {
    TextConversion out;
    out.text = text;
    std::string converted;
    if (json_form) {
        json tree = json::parse(text, nullptr, false);
        if (tree.is_discarded() || !tree.is_object()) {
            out.problems.push_back("The text is not a JSON table.");
            return out;
        }
        const auto version = tree.find("caliper_blueprint");
        if (version == tree.end() || !version->is_number_integer() || *version != kFormat4) return out;
        int indent = -1;
        for (const int n : {1, 2, 4})
            if (json_text(tree, n) == text) indent = n;
        if (indent < 0) {
            out.problems.push_back("The JSON text is not the indented text of its tree. This needs a change by hand.");
            return out;
        }
        const Format4Conversion conversion = convert_from_format_4(tree);
        for (const Diagnostic& d : conversion.diagnostics)
            out.problems.push_back(d.path + ": " + d.message + " This needs a change by hand.");
        if (!out.problems.empty()) return out;
        converted = json_text(tree, indent);
    } else {
        const auto edits = toml_edits(text, out.problems);
        if (!edits || edits->empty()) return out;
        converted = apply(text, *edits, out.problems);
        if (!out.problems.empty()) return out;
    }
    prove(text, converted, json_form, out.problems);
    if (!out.problems.empty()) return out;
    out.text = std::move(converted);
    out.changed = true;
    return out;
}

}  // namespace caliper_builder::blueprint
