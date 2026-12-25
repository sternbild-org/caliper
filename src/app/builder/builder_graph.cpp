// The graph reads selection values without an ImGui context.
#include "app/builder/builder_graph.h"

#include "app/builder/builder_pane.h"
#include "app/builder/node_editor_draw.h"
#include "app/builder/node_editor_edit.h"
#include "protocol/caliper_codes.gen.h"

#include <utility>

namespace caliper_host {

namespace cb = caliper_builder;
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
    return {planner({}).plan_delete_nodes(keys), GraphEdit::View::clear_selection};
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
        return GraphEdit{edit.plan_disconnect_many(selected_edges), GraphEdit::View::clear_selection};
    if (!selected_nodes.empty())
        return GraphEdit{edit.plan_delete_nodes(selected_nodes), GraphEdit::View::clear_selection};
    return std::nullopt;
}

BuilderGraph BuilderPane::graph_edits() const {
    return {open_->blueprint, pieces_, *port_, sources(), selection_.panel()};
}

bool BuilderPane::run_graph_plan(GraphEdit edit, const std::string& merge) {
    if (blocked()) return false;
    auto& plan = edit.plan;
    if (plan.refusal) return refuse(plan.refusal);
    PanePlan pp = simulate(std::move(plan.commands));
    pp.focus_panel = std::move(plan.focus_panel);
    pp.focus_source = std::move(plan.focus_source);
    const bool ok = run_plan(std::move(pp), merge);
    if (auto* graph = graph_state(); ok && graph) {
        if (!plan.select_node.empty()) graph->selection.request_node(plan.select_node);
        if (edit.view == GraphEdit::View::clear_selection) graph->selection.request_clear();
        if (edit.view == GraphEdit::View::reset) graph->reset_view();
    }
    return ok;
}

bool BuilderPane::graph_connect(const std::string& from_node, const std::string& from_port, const std::string& to_node,
                                const std::string& to_port) {
    if (blocked()) return false;
    return run_graph_plan(graph_edits().connect(from_node, from_port, to_node, to_port));
}

bool BuilderPane::graph_disconnect(const GraphEdge& edge) {
    if (blocked()) return false;
    return run_graph_plan(graph_edits().disconnect(edge));
}

bool BuilderPane::graph_disconnect(const std::string& from_node, const std::string& from_port,
                                   const std::string& to_node, const std::string& to_port) {
    if (blocked()) return false;
    auto edit = graph_edits().disconnect(from_node, from_port, to_node, to_port);
    if (edit) return run_graph_plan(std::move(*edit));
    return refuse(cb::Error(caliper_codes::kBuilderNoTarget, "No matching wire found to disconnect.", ""));
}

bool BuilderPane::graph_add_node(const NodeAddRequest& req) {
    if (blocked()) return false;
    return run_graph_plan(graph_edits().add_node(req));
}

bool BuilderPane::graph_delete_nodes(const std::vector<std::string>& node_keys) {
    if (blocked()) return false;
    return run_graph_plan(graph_edits().delete_nodes(node_keys));
}

bool BuilderPane::graph_delete_selection() {
    if (blocked()) return false;
    auto* graph = graph_state();
    if (!graph) return false;
    auto edit = graph_edits().delete_selection(graph->selection);
    return edit && run_graph_plan(std::move(*edit));
}

bool BuilderPane::graph_commit_positions(const std::map<std::string, std::pair<double, double>>& positions) {
    if (blocked()) return false;
    NodeEditPlan plan = plan_commit_node_positions(open_->blueprint, positions);
    if (plan.refusal) {
        if (plan.refusal.code == caliper_codes::kBuilderNothing) {
            error_ = {};
            return true;
        }
        return refuse(plan.refusal);
    }
    const bool own = !in_gesture();
    if (own) begin_gesture("graph.move");
    const bool ok = run_graph_plan({std::move(plan)}, "pos");
    if (own) end_gesture();
    return ok;
}

bool BuilderPane::graph_auto_layout() {
    if (blocked()) return false;
    return run_graph_plan({plan_auto_layout(open_->blueprint), GraphEdit::View::reset});
}

GraphLiveCommand GraphLiveCommand::state(const std::string& id, const nlohmann::json& value) {
    GraphLiveCommand result;
    result.command.name = "state.set";
    result.command.args = {{"id", id}, {"value", value}};
    result.command.origin = cb::CommandOrigin::ui;
    return result;
}

GraphLiveCommand GraphLiveCommand::control(const std::string& id, const nlohmann::json& value) {
    GraphLiveCommand result;
    result.command.name = "control.set";
    result.command.args = {{"id", id}, {"value", value}};
    result.command.origin = cb::CommandOrigin::ui;
    return result;
}

GraphLiveCommand GraphLiveCommand::trigger(const blueprint::Blueprint& open, const std::string& control_id,
                                           const BuilderPort& port) {
    GraphLiveCommand result;
    const auto* ctl = open.find_control(control_id);
    if (!ctl) {
        result.refusal = cb::Error(caliper_codes::kControlNotFound,
                                   "The open blueprint has no control " + control_id + ".", "id");
        return result;
    }
    auto& inv = result.command;
    inv.origin = cb::CommandOrigin::ui;
    const auto live = port.live_snapshot();
    inv.source_panel = control_id;
    inv.control_attachment = live.attachment;
    if (ctl->bind == "run:pause") {
        const auto& state = live.run.state;
        inv.name = "run.pause";
        inv.args = {{"op", state == "paused" || state == "pausing" ? "resume" : "pause"}};
    } else if (ctl->bind.rfind("action:", 0) == 0) {
        inv.name = "run.action";
        inv.args = {{"name", ctl->bind.substr(7)}};
    } else {
        result.refusal = cb::Error(caliper_codes::kControlNotSettable,
                                   "The control " + control_id + " cannot be triggered directly.", "id");
    }
    return result;
}

bool BuilderPane::graph_set_live_state(const std::string& state_id, const nlohmann::json& value) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    return submit_input(GraphLiveCommand::state(state_id, value).command);
}

bool BuilderPane::graph_set_live_control(const std::string& control_id, const nlohmann::json& value) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    return submit_input(GraphLiveCommand::control(control_id, value).command);
}

bool BuilderPane::graph_trigger_live_control(const std::string& control_id) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    auto request = GraphLiveCommand::trigger(open_->blueprint, control_id, *port_);
    if (request.refusal) return refuse(std::move(request.refusal));
    return submit_input(std::move(request.command));
}

}  // namespace caliper_host
