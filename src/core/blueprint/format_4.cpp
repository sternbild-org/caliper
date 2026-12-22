// The reader of blueprint format 4 (format_4.h). Each rule below is one row of Conversion to Format 5
// in docs/development/blueprint-format-4.md.
#include <core/blueprint/format_4.h>

#include "core/blueprint/internal.h"
#include "protocol/caliper_codes.gen.h"

namespace caliper_builder::blueprint {

using detail::index_path;
using detail::json;
using detail::key_path;

namespace {

// Renames the key `from` of the table `o` to `to`, and records the move under `path`. The key stays
// when the table already holds `to`.
void rename(json& o, const std::string& from, const std::string& to, const std::string& path,
            std::vector<MovedValue>* moved) {
    const auto it = o.find(from);
    if (it == o.end() || o.contains(to)) return;
    json value = std::move(*it);
    o.erase(it);
    o[to] = std::move(value);
    if (moved) moved->push_back({key_path(path, from), key_path(path, to)});
}

void convert_entity(json& entity, const std::string& path, std::vector<MovedValue>* moved) {
    if (!entity.is_object()) return;
    rename(entity, "draw", "part", path, moved);
}

void convert_panel(json& panel, const std::string& path, std::vector<MovedValue>* moved) {
    if (!panel.is_object()) return;
    rename(panel, "primitive", "kind", path, moved);
    if (auto options = panel.find("options"); options != panel.end() && options->is_object()) {
        const std::string op = key_path(path, "options");
        rename(*options, "view_camera", "camera", op, moved);
        rename(*options, "views", "cameras", op, moved);
    }
    if (auto entities = panel.find("entity"); entities != panel.end() && entities->is_array()) {
        const std::string ep = key_path(path, "entity");
        for (std::size_t i = 0; i < entities->size(); ++i) convert_entity((*entities)[i], index_path(ep, i), moved);
    }
}

}  // namespace

Format4Conversion convert_from_format_4(json& document) {
    Format4Conversion out;
    document["caliper_blueprint"] = kFormatVersion;
    if (auto panels = document.find("panel"); panels != document.end() && panels->is_array()) {
        for (std::size_t i = 0; i < panels->size(); ++i)
            convert_panel((*panels)[i], index_path("panel", i), &out.moved);
    }
    // Pieces replaced stages. Format 4 opened a blueprint without its stages, with a warning for
    // each one, and dropped the review hash of each stage.
    if (auto stages = document.find("stage"); stages != document.end()) {
        if (stages->is_array()) {
            for (std::size_t i = 0; i < stages->size(); ++i)
                out.diagnostics.push_back(stage_replaced((*stages)[i], index_path("stage", i)));
        } else {
            out.diagnostics.push_back({Severity::error, caliper_codes::kBlueprintWrongType,
                                       "stage must be an array of tables; write each one as [[stage]].", "stage"});
        }
        document.erase(stages);
    }
    if (auto provenance = document.find("provenance"); provenance != document.end() && provenance->is_object()) {
        if (auto reviewed = provenance->find("reviewed"); reviewed != provenance->end() && reviewed->is_array()) {
            json kept = json::array();
            for (json& item : *reviewed) {
                const auto target = item.is_object() ? item.find("target") : item.end();
                const bool stage = target != item.end() && target->is_string() &&
                                   target->get_ref<const std::string&>().rfind("stage:", 0) == 0;
                if (!stage) kept.push_back(std::move(item));
            }
            *reviewed = std::move(kept);
        }
    }
    return out;
}

void convert_panel_from_format_4(json& panel) { convert_panel(panel, "", nullptr); }

void convert_entity_from_format_4(json& entity) { convert_entity(entity, "", nullptr); }

void move_positions(SourceMap& positions, const std::vector<MovedValue>& moved) {
    for (const MovedValue& m : moved) {
        // The value itself and every value below it: "a.b", "a.b.c" and "a.b[0]".
        std::vector<std::pair<std::string, Position>> found;
        for (auto it = positions.lower_bound(m.from); it != positions.end(); ++it) {
            const std::string& p = it->first;
            if (p.compare(0, m.from.size(), m.from) != 0) break;
            if (p.size() == m.from.size() || p[m.from.size()] == '.' || p[m.from.size()] == '[')
                found.emplace_back(p, it->second);
        }
        for (const auto& [p, at] : found) {
            positions.erase(p);
            positions[m.to + p.substr(m.from.size())] = at;
        }
    }
}

}  // namespace caliper_builder::blueprint
