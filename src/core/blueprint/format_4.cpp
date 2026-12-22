// The reader of blueprint format 4 (format_4.h). Each rule below is one row of Conversion to Format 5
// in docs/development/blueprint-format-4.md.
#include <core/blueprint/format_4.h>

#include <core/blueprint/layout.h>

#include <cmath>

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

// A split gives its proportion as shares. A format 4 split with a ratio gets the two shares in
// percent. A ratio that format 4 refused gives the refusal of the format 4 validator.
void convert_layout(json& node, const std::string& path, Format4Conversion& out) {
    if (!node.is_object()) return;
    for (const char* list : {"children", "tabs"}) {
        const auto it = node.find(list);
        if (it == node.end() || !it->is_array()) continue;
        const std::string lp = key_path(path, list);
        for (std::size_t i = 0; i < it->size(); ++i) convert_layout((*it)[i], index_path(lp, i), out);
    }
    const auto ratio = node.find("ratio");
    if (ratio == node.end() || !node.contains("split")) return;
    const std::string rp = key_path(path, "ratio");
    const auto children = node.find("children");
    if (!ratio->is_number()) {
        out.diagnostics.push_back({Severity::error, caliper_codes::kBlueprintWrongType,
                                   rp + " must be a number from 0.05 to 0.95.", rp});
    } else if (node.contains("shares")) {
        out.diagnostics.push_back({Severity::error, caliper_codes::kBlueprintBadLayout,
                                   path + " has both ratio and shares; shares replace the ratio.",
                                   key_path(path, "shares")});
    } else if (children == node.end() || !children->is_array() || children->size() != 2) {
        out.diagnostics.push_back({Severity::error, caliper_codes::kBlueprintBadLayout,
                                   "ratio applies only to a split of exactly two children; a split of more shares "
                                   "its space equally.",
                                   rp});
    } else if (const double r = ratio->get<double>(); !std::isfinite(r) || r < 0.05 || r > 0.95) {
        out.diagnostics.push_back({Severity::error, caliper_codes::kBlueprintOutOfRange,
                                   rp + " must be from 0.05 to 0.95.", rp});
    } else {
        node["shares"] = two_way_shares(r);
        out.moved.push_back({rp, key_path(path, "shares")});
    }
    node.erase("ratio");
}

}  // namespace

Format4Conversion convert_from_format_4(json& document) {
    Format4Conversion out;
    document["caliper_blueprint"] = kFormatVersion;
    if (auto panels = document.find("panel"); panels != document.end() && panels->is_array()) {
        for (std::size_t i = 0; i < panels->size(); ++i)
            convert_panel((*panels)[i], index_path("panel", i), &out.moved);
    }
    if (auto layout = document.find("layout"); layout != document.end()) convert_layout(*layout, "layout", out);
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
