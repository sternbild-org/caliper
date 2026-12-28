// BuilderSources builds the palette rows and selects the visible items for the frame thread.
// The pane owns the catalog and the selection. A missing piece name excludes the entry.
#pragma once

#include "app/builder/builder_pane_edits.h"
#include "core/blueprint/blueprint.h"
#include "core/session/frame_snapshot.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace caliper_host {

// One row of the Sources palette: a catalog source, a source of the open
// blueprint (the group "Blueprint"), which carries its transforms, or a piece (the
// group "Pieces"), whose key is "piece:<from>/<name>@<version>".
struct PaneSource {
    enum class Group { blueprint, table, tensor, live, feed, piece, metric };
    Group group = Group::table;
    std::string key;          // the catalog id ("table:run42_metrics"), or "blueprint:<id>"
    std::string name;         // the catalog name, or the blueprint source's id
    std::string catalog;      // the catalog id it reads; "" for a blueprint source over SQL or another source
    PaneShape shape;          // after its transforms, for a blueprint source
    std::string shape_text;   // pane_shape_text(shape)
    std::string blueprint_id;      // the blueprint source's id; for a catalog row, the blueprint source that reads it unchanged
    int transforms = 0;       // a blueprint source's transforms
    // A metric's run and tag, from its catalog origin; run -1 for other rows.
    std::int64_t run = -1;
    std::string run_name, experiment, tag;
    // A piece's pin without its hash ({name, version, from}), which its
    // program takes and the session completes with the hash; null for other
    // rows. Its inputs' names, which a program binds, and whether it draws.
    nlohmann::json piece;
    std::vector<std::string> inputs;
    bool draws = false;
};
// "Blueprint", "Tables", "Tensors", "Live", "Feeds", "Pieces", "Metrics"
const char* pane_group_label(PaneSource::Group g);
// The rows of the group Pieces from a piece.list result, in its order (the
// library, then the workspace and the inline pieces, by name and version):
// the name <name>@<version>, the shape text "<from> · <description>". An
// entry without a name is left out; nothing throws on a malformed result.
std::vector<PaneSource> pane_piece_rows(const nlohmann::json& piece_list_result);

// One line of the Sources list as it is drawn. Metrics are grouped by run:
// a run's line, newest run (highest id) first, opens to its metrics; only
// the newest kPaneRunsShown runs are listed until "Show all", and a filter
// searches every run. Every other row is a source line, as are a run's
// metrics, which are nested under it.
struct PaneListItem {
    enum class Kind { source, run, more };
    Kind kind = Kind::source;
    const PaneSource* source = nullptr;   // source: the row
    bool nested = false;                  // source: a metric under its run
    std::int64_t run = -1;                // run
    std::string name;                     // run: its name, or "Run <id>"; more: the label
    std::string experiment;               // run
    int metrics = 0;                      // run: its metrics; more: the runs in all
    bool open = false;                    // run: its metrics are shown
};
constexpr size_t kPaneRunsShown = 5;

// Each visible item borrows its source until the next rebuild.
class BuilderSources {
public:
    void rebuild(const caliper_builder::blueprint::Blueprint* blueprint,
                 const std::map<std::string, PaneShape>& shapes,
                 const caliper_builder::FrameCatalog* catalog, const nlohmann::json& pieces);
    const std::vector<PaneSource>& rows() const { return rows_; }
    const std::vector<PaneListItem>& list_items() const;
    std::vector<const PaneSource*> visible_sources() const;
    const PaneSource* find_source(const std::string& key) const;
    const std::string& filter() const { return filter_; }
    void set_filter(std::string text);
    bool expanded(const std::string& key) const { return expanded_.count(key) != 0; }
    void toggle_expanded(const std::string& key);
    bool show_all_runs() const { return show_all_runs_; }
    void set_show_all_runs(bool on);

private:
    std::vector<PaneSource> rows_;
    std::string filter_;
    std::set<std::string> expanded_;
    bool show_all_runs_ = false;
    mutable std::vector<PaneListItem> items_;
    mutable bool items_dirty_ = true;
};

}  // namespace caliper_host
