// The palette keeps metrics of each run together and preserves the order of piece.list.
#include "app/builder/builder_sources.h"

#include "core/catalog/catalog_entry.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace caliper_host {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

namespace {

PaneSource::Group group_of_kind(cb::CatalogKind kind) {
    if (kind == cb::CatalogKind::tensor) return PaneSource::Group::tensor;
    if (kind == cb::CatalogKind::live) return PaneSource::Group::live;
    if (kind == cb::CatalogKind::feed) return PaneSource::Group::feed;
    if (kind == cb::CatalogKind::metric) return PaneSource::Group::metric;
    return PaneSource::Group::table;
}

PaneShape shape_of_entry(const cb::CatalogEntry& e) {
    PaneShape s;
    if (e.columns) {
        s.known = true;
        s.tabular = true;
        for (const auto& c : *e.columns)
            s.columns.push_back({c.name, c.type, pane_type_numeric(c.type)});
        if (e.rows) s.rows = *e.rows;
    } else if (e.shape) {
        s.known = true;
        s.dims = *e.shape;
        if (e.dtype) s.dtype = cb::catalog_dtype_name(*e.dtype);
    }
    return s;
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

}  // namespace

const char* pane_group_label(PaneSource::Group g) {
    switch (g) {
        case PaneSource::Group::blueprint: return "Blueprint";
        case PaneSource::Group::table: return "Tables";
        case PaneSource::Group::tensor: return "Tensors";
        case PaneSource::Group::live: return "Live";
        case PaneSource::Group::feed: return "Feeds";
        case PaneSource::Group::piece: return "Pieces";
        case PaneSource::Group::metric: return "Metrics";
    }
    return "";
}

std::vector<PaneSource> pane_piece_rows(const json& result) {
    std::vector<PaneSource> out;
    if (!result.is_object() || !result.contains("pieces") || !result["pieces"].is_array()) return out;
    auto text = [](const json& o, const char* k) {
        const auto it = o.find(k);
        return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    for (const json& p : result["pieces"]) {
        if (!p.is_object()) continue;
        const std::string name = text(p, "name");
        if (name.empty()) continue;
        std::string from = text(p, "from");
        if (from.empty()) from = "library";
        // Built-in Component Kit pieces (`panel_*` and `control_*`) back declarative
        // blueprint panels and controls rather than standalone Sources rows; agents
        // and users still inspect or fork them via piece.list / piece.show / piece.copy.
        if (from == "library" && (name.rfind("panel_", 0) == 0 || name.rfind("control_", 0) == 0)) {
            continue;
        }
        const auto v = p.find("version");
        const std::int64_t version = v != p.end() && v->is_number_integer() ? v->get<std::int64_t>() : 1;
        PaneSource r;
        r.group = PaneSource::Group::piece;
        r.name = name + "@" + std::to_string(version);
        r.key = "piece:" + from + "/" + r.name;
        const std::string description = text(p, "description");
        r.shape_text = description.empty() ? from : from + " \xc2\xb7 " + description;   // "workspace · Bars of ..."
        r.piece = {{"name", name}, {"version", version}, {"from", from}};
        if (const auto in = p.find("inputs"); in != p.end() && in->is_array())
            for (const json& n : *in)
                if (n.is_string()) r.inputs.push_back(n.get<std::string>());
        if (const auto d = p.find("draws"); d != p.end() && d->is_boolean()) r.draws = d->get<bool>();
        out.push_back(std::move(r));
    }
    return out;
}

void BuilderSources::rebuild(const blueprint::Blueprint* s, const std::map<std::string, PaneShape>& shapes,
                             const cb::FrameCatalog* catalog, const json& pieces) {
    rows_.clear();
    if (s) {
        for (const auto& src : s->sources) {
            PaneSource r;
            r.group = PaneSource::Group::blueprint;
            r.key = "blueprint:" + src.id;
            r.name = src.id;
            r.catalog = src.catalog.value_or("");
            r.blueprint_id = src.id;
            r.transforms = (int)src.transforms.size();
            const auto it = shapes.find(src.id);
            if (it != shapes.end()) r.shape = it->second;
            // A table's rows, from its catalog entry.
            if (r.shape.tabular && src.catalog && src.transforms.empty() && !src.from && catalog) {
                const auto it = catalog->entries.find(*src.catalog);
                if (it != catalog->entries.end() && it->second.rows) r.shape.rows = *it->second.rows;
            }
            r.shape_text = pane_shape_text(r.shape);
            rows_.push_back(std::move(r));
        }
    }
    std::vector<PaneSource> cat;
    if (catalog) for (const auto& [id, e] : catalog->entries) {
        PaneSource r;
        r.key = id;
        r.group = group_of_kind(e.kind);
        r.name = e.name;
        r.catalog = id;
        r.shape = shape_of_entry(e);
        r.shape_text = pane_shape_text(r.shape);
        if (r.group == PaneSource::Group::metric) {
            r.run = e.origin.run.value_or(-1);
            r.run_name = e.origin.run_name.value_or("");
            r.experiment = e.origin.experiment.value_or("");
            r.tag = e.origin.tag.value_or(r.name);
        }
        if (s)
            for (const auto& src : s->sources)
                if (src.catalog && *src.catalog == r.key && src.transforms.empty() && !src.from) {
                    r.blueprint_id = src.id;
                    break;
                }
        cat.push_back(std::move(r));
    }
    for (auto& r : pane_piece_rows(pieces)) cat.push_back(std::move(r));
    // Metrics newest run first, then by tag; pieces in piece.list's order; the rest by name.
    std::stable_sort(cat.begin(), cat.end(), [](const PaneSource& a, const PaneSource& b) {
        if (a.group != b.group) return a.group < b.group;
        if (a.group == PaneSource::Group::piece) return false;
        if (a.group == PaneSource::Group::metric && a.run != b.run) return a.run > b.run;
        if (a.group == PaneSource::Group::metric) return a.tag != b.tag ? a.tag < b.tag : a.name < b.name;
        return a.name < b.name;
    });
    for (auto& r : cat) rows_.push_back(std::move(r));
    items_dirty_ = true;
}

const std::vector<PaneListItem>& BuilderSources::list_items() const {
    if (!items_dirty_) return items_;
    items_dirty_ = false;
    items_.clear();
    const std::string f = lower(filter_);
    auto matches = [&](const PaneSource& r) {
        if (f.empty()) return true;
        if (lower(r.name).find(f) != std::string::npos || lower(r.key).find(f) != std::string::npos) return true;
        if (r.group == PaneSource::Group::metric &&
            (lower(r.run_name).find(f) != std::string::npos || lower(r.experiment).find(f) != std::string::npos ||
             lower(r.tag).find(f) != std::string::npos))
            return true;
        for (const auto& c : r.shape.columns)
            if (lower(c.name).find(f) != std::string::npos) return true;
        return false;
    };
    // rows_ holds a run's metrics together, newest run first (rebuild).
    size_t runs_listed = 0, runs_total = 0;
    for (size_t i = 0; i < rows_.size();) {
        const PaneSource& r = rows_[i];
        if (r.group != PaneSource::Group::metric) {
            if (matches(r)) {
                PaneListItem it;
                it.source = &r;
                items_.push_back(it);
            }
            ++i;
            continue;
        }
        size_t end = i;
        while (end < rows_.size() && rows_[end].group == PaneSource::Group::metric && rows_[end].run == r.run) ++end;
        ++runs_total;
        PaneListItem run;
        run.kind = PaneListItem::Kind::run;
        run.run = r.run;
        run.name = !r.run_name.empty() ? r.run_name : "Run " + std::to_string(r.run);
        run.experiment = r.experiment;
        run.metrics = (int)(end - i);
        // A filter lists every run with a match, open; a run whose name or
        // experiment matches shows all its metrics.
        const bool run_matches = !f.empty() && (lower(run.name).find(f) != std::string::npos ||
                                                lower(r.experiment).find(f) != std::string::npos ||
                                                std::to_string(r.run).find(f) == 0);
        std::vector<const PaneSource*> shown;
        for (size_t k = i; k < end; ++k)
            if (f.empty() || run_matches || matches(rows_[k])) shown.push_back(&rows_[k]);
        const bool listed = !f.empty() ? !shown.empty() : (show_all_runs_ || runs_listed < kPaneRunsShown);
        if (listed) {
            ++runs_listed;
            run.open = !f.empty() || expanded("run:" + std::to_string(r.run));
            items_.push_back(run);
            if (run.open)
                for (const PaneSource* m : shown) {
                    PaneListItem it;
                    it.source = m;
                    it.nested = true;
                    items_.push_back(it);
                }
        }
        i = end;
    }
    if (f.empty() && runs_total > kPaneRunsShown) {
        // After the last run: Show all, or back to the newest few.
        PaneListItem more;
        more.kind = PaneListItem::Kind::more;
        more.metrics = (int)runs_total;
        more.name = show_all_runs_ ? "Show fewer" : "Show all";
        items_.push_back(more);   // metrics are the last group
    }
    return items_;
}

std::vector<const PaneSource*> BuilderSources::visible_sources() const {
    std::vector<const PaneSource*> out;
    for (const auto& it : list_items())
        if (it.kind == PaneListItem::Kind::source) out.push_back(it.source);
    return out;
}

const PaneSource* BuilderSources::find_source(const std::string& key) const {
    for (const auto& r : rows_)
        if (r.key == key) return &r;
    return nullptr;
}

void BuilderSources::toggle_expanded(const std::string& key) {
    if (!expanded_.erase(key)) expanded_.insert(key);
    items_dirty_ = true;
}

void BuilderSources::set_filter(std::string text) {
    if (text != filter_) items_dirty_ = true;
    filter_ = std::move(text);
}

void BuilderSources::set_show_all_runs(bool on) {
    if (on != show_all_runs_) items_dirty_ = true;
    show_all_runs_ = on;
}

}  // namespace caliper_host
