// The graph reads selection values without an ImGui context.
#include "app/builder/builder_graph.h"

#include <utility>

namespace caliper_host {

namespace blueprint = caliper_builder::blueprint;
using nlohmann::json;

BuilderGraph::BuilderGraph(const blueprint::Blueprint& open, const json& pieces, const BuilderPort& port,
                           const std::vector<PaneSource>& sources, const std::string& focus)
    : open_(open), pieces_(pieces), port_(port), sources_(sources), focus_(focus),
      model_(build_node_graph(open, make_default_piece_lookup(open, &pieces))) {}

NodeEditPlanner BuilderGraph::planner(std::vector<std::string> catalog) const {
    return NodeEditPlanner(NodeEditContext{open_, model_, port_.resolver(), &pieces_, std::move(catalog), focus_});
}

std::vector<std::string> BuilderGraph::catalog_ids() const {
    std::vector<std::string> cat_ids;
    for (const auto& r : sources_)
        if (r.group != PaneSource::Group::blueprint && r.group != PaneSource::Group::piece && !r.catalog.empty())
            cat_ids.push_back(r.catalog);
    return cat_ids;
}

GraphEdit BuilderGraph::connect(const std::string& from_node, const std::string& from_port,
                                const std::string& to_node, const std::string& to_port) const {
    return {planner(catalog_ids()).plan_connect(from_node, from_port, to_node, to_port)};
}

GraphEdit BuilderGraph::disconnect(const GraphEdge& edge) const {
    return {planner({}).plan_disconnect(edge)};
}

std::optional<GraphEdit> BuilderGraph::disconnect(const std::string& from_node, const std::string& from_port,
                                                  const std::string& to_node, const std::string& to_port) const {
    for (const auto& edge : model_.edges) {
        if (edge.from_node == from_node && edge.from_port == from_port && edge.to_node == to_node &&
            edge.to_port == to_port)
            return disconnect(edge);
    }
    return std::nullopt;
}

GraphEdit BuilderGraph::add_node(const NodeAddRequest& request) const {
    return {planner(catalog_ids()).plan_add_node(request)};
}

GraphEdit BuilderGraph::delete_nodes(const std::vector<std::string>& keys) const {
    return {planner({}).plan_delete_nodes(keys), GraphViewRequest::clear_selection};
}

std::optional<GraphEdit> BuilderGraph::delete_selection(const NodeEditorSelection& selection) const {
    auto edit = planner({});
    std::vector<GraphEdge> selected_edges;
    for (const auto& lkey : selection.links()) {
        for (const auto& e : model_.edges) {
            if (e.key == lkey) {
                selected_edges.push_back(e);
                break;
            }
        }
    }
    const std::vector<std::string> selected_nodes = selection.nodes();
    if (!selected_edges.empty() && selected_nodes.empty())
        return GraphEdit{edit.plan_disconnect_many(selected_edges), GraphViewRequest::clear_selection};
    if (!selected_nodes.empty())
        return GraphEdit{edit.plan_delete_nodes(selected_nodes), GraphViewRequest::clear_selection};
    return std::nullopt;
}

}  // namespace caliper_host
