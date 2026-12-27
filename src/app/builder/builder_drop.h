// The drop planner builds and caches panel and slot previews on the frame thread.
// Each plan reads one blueprint and selection. Only the pane can submit a plan.
#pragma once

#include "app/builder/builder_pane_layout.h"
#include "app/builder/builder_plan.h"
#include "app/builder/builder_port.h"
#include "app/builder/builder_selection.h"
#include "app/builder/builder_sources.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace caliper_host {

// What is dragged.
struct DragPayload {
    enum class Kind { none, source, column, primitive, panel };
    Kind kind = Kind::none;
    std::string source;   // source and column: the row's key
    std::string column;   // column
    caliper_builder::blueprint::Primitive primitive = caliper_builder::blueprint::Primitive::series;
    std::string panel;    // panel
    bool operator==(const DragPayload& o) const {
        return kind == o.kind && source == o.source && column == o.column && primitive == o.primitive &&
               panel == o.panel;
    }
};

// A plan reads the current document and selection. Only the pane can submit it.
class DropPlanner {
public:
    DropPlanner(const caliper_builder::blueprint::Blueprint* open, const BuilderPort& port,
                const BuilderSources& sources, const BuilderSelection& selection,
                const std::map<std::string, PaneShape>& shapes)
        : open_(open), port_(port), sources_(sources), selection_(selection), blueprint_shapes_(shapes) {}

    PanePlan add(std::optional<caliper_builder::blueprint::Primitive> primitive) const;
    PanePlan plan_drop(const DragPayload& payload, const DropHit& hit) const;
    std::vector<PaneSlot> drop_slots(const std::string& panel_id) const;
    std::string add_key(std::optional<caliper_builder::blueprint::Primitive> primitive) const;

private:
    // The blueprint source a row binds as (existing or to add) and its shape.
    struct Resolved {
        std::string id;                                   // the blueprint source id
        std::optional<caliper_builder::CommandInvocation> add;   // source.add when it is not in the blueprint
        PaneShape shape;
        caliper_builder::Error error;
    };
    Resolved resolve_row(const std::string& key) const;
    PanePlan plan_new_panel(const std::string& key, const std::string& column,
                            std::optional<caliper_builder::blueprint::Primitive> primitive, const DropHit& hit) const;
    // A piece row added or dropped: program.create of an instance of it in
    // the scene panel under the drop (its centre or a slot), or the focused
    // one for an Add. A piece with inputs, a primitive, an edge or the whole
    // layout as the target, and a panel that is no scene panel are refused.
    PanePlan plan_piece(const PaneSource& row, std::optional<caliper_builder::blueprint::Primitive> primitive,
                        const DropHit& hit) const;
    PanePlan simulate(std::vector<caliper_builder::CommandInvocation> commands) const;

    const caliper_builder::blueprint::Blueprint* open_;
    const BuilderPort& port_;
    const BuilderSources& sources_;
    const BuilderSelection& selection_;
    const std::map<std::string, PaneShape>& blueprint_shapes_;
};

class BuilderDrop {
public:
    void clear_primitives() { primitive_plans_.clear(); }
    void refresh(const std::string& text);
    const PanePlan& add(const DropPlanner& planner, std::optional<caliper_builder::blueprint::Primitive> primitive);
    const PanePlan& preview(const DropPlanner& planner, const DragPayload& payload, const DropHit& hit);
    const PanePlan* find(const DragPayload& payload, const DropHit& hit) const;

private:
    std::map<std::string, PanePlan> primitive_plans_;
    std::map<std::string, PanePlan> plans_;
    std::string plans_text_;
};

}  // namespace caliper_host
