// BuilderGraph plans a graph edit and its selection or view request on the frame thread.
// The caller supplies the current document and applies the request after a successful edit.
#pragma once

#include "app/builder/builder_plan.h"
#include "app/builder/builder_port.h"
#include "app/builder/builder_sources.h"
#include "app/builder/node_editor_edit.h"
#include "app/builder/node_editor_selection.h"

#include <optional>
#include <string>
#include <vector>

namespace caliper_host {

struct GraphEdit {
    NodeEditPlan plan;
    GraphViewRequest view = GraphViewRequest::keep;
};

class BuilderGraph {
public:
    BuilderGraph(const caliper_builder::blueprint::Blueprint& open, const nlohmann::json& pieces,
                 const BuilderPort& port, const std::vector<PaneSource>& sources, const std::string& focus);

    GraphEdit connect(const std::string& from_node, const std::string& from_port, const std::string& to_node,
                      const std::string& to_port) const;
    GraphEdit disconnect(const GraphEdge& edge) const;
    std::optional<GraphEdit> disconnect(const std::string& from_node, const std::string& from_port,
                                        const std::string& to_node, const std::string& to_port) const;
    GraphEdit add_node(const NodeAddRequest& request) const;
    GraphEdit delete_nodes(const std::vector<std::string>& keys) const;
    std::optional<GraphEdit> delete_selection(const NodeEditorSelection& selection) const;

private:
    NodeEditPlanner planner(std::vector<std::string> catalog) const;
    std::vector<std::string> catalog_ids() const;

    const caliper_builder::blueprint::Blueprint& open_;
    const nlohmann::json& pieces_;
    const BuilderPort& port_;
    const std::vector<PaneSource>& sources_;
    const std::string& focus_;
    NodeGraphModel model_;
};

}  // namespace caliper_host
