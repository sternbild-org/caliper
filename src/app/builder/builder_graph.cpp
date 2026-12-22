// The builder pane applies node edits and live commands on the frame thread.
// The pane owns the selection and reports command refusals to the caller.
#include "app/builder/builder_pane.h"
#include "app/builder/node_editor_draw.h"
#include "app/builder/node_editor_edit.h"
#include "protocol/caliper_codes.gen.h"

#include <utility>

namespace caliper_host {

namespace cb = caliper_builder;
namespace blueprint = caliper_builder::blueprint;

bool BuilderPane::run_graph_plan(NodeEditPlan plan, const std::string& merge) {
    if (blocked()) return false;
    if (plan.refusal) return refuse(plan.refusal);
    PanePlan pp = simulate(std::move(plan.commands));
    pp.focus_panel = std::move(plan.focus_panel);
    pp.focus_source = std::move(plan.focus_source);
    const bool ok = run_plan(std::move(pp), merge);
    if (auto* graph = graph_state(); ok && !plan.select_node.empty() && graph) {
        graph->pending_select_node = plan.select_node;
    }
    return ok;
}

bool BuilderPane::graph_connect(const std::string& from_node, const std::string& from_port, const std::string& to_node,
                                const std::string& to_port) {
    if (blocked()) return false;
    const NodeGraphModel model =
        build_node_graph(open_->blueprint, make_default_piece_lookup(open_->blueprint, &pieces_));
    std::vector<std::string> cat_ids;
    for (const auto& r : rows_)
        if (r.group != PaneSource::Group::blueprint && r.group != PaneSource::Group::piece && !r.catalog.empty())
            cat_ids.push_back(r.catalog);
    NodeEditPlanner planner(
        NodeEditContext{open_->blueprint, model, port_->resolver(), &pieces_, std::move(cat_ids), focus_panel_});
    return run_graph_plan(planner.plan_connect(from_node, from_port, to_node, to_port));
}

bool BuilderPane::graph_disconnect(const GraphEdge& edge) {
    if (blocked()) return false;
    const NodeGraphModel model =
        build_node_graph(open_->blueprint, make_default_piece_lookup(open_->blueprint, &pieces_));
    NodeEditPlanner planner(NodeEditContext{open_->blueprint, model, port_->resolver(), &pieces_, {}, focus_panel_});
    return run_graph_plan(planner.plan_disconnect(edge));
}

bool BuilderPane::graph_disconnect(const std::string& from_node, const std::string& from_port,
                                   const std::string& to_node, const std::string& to_port) {
    if (blocked()) return false;
    const NodeGraphModel model =
        build_node_graph(open_->blueprint, make_default_piece_lookup(open_->blueprint, &pieces_));
    for (const auto& edge : model.edges) {
        if (edge.from_node == from_node && edge.from_port == from_port && edge.to_node == to_node &&
            edge.to_port == to_port) {
            NodeEditPlanner planner(
                NodeEditContext{open_->blueprint, model, port_->resolver(), &pieces_, {}, focus_panel_});
            return run_graph_plan(planner.plan_disconnect(edge));
        }
    }
    return refuse(cb::Error(caliper_codes::kBuilderNoTarget, "No matching wire found to disconnect.", ""));
}

bool BuilderPane::graph_add_node(const NodeAddRequest& req) {
    if (blocked()) return false;
    const NodeGraphModel model =
        build_node_graph(open_->blueprint, make_default_piece_lookup(open_->blueprint, &pieces_));
    std::vector<std::string> cat_ids;
    for (const auto& r : rows_)
        if (r.group != PaneSource::Group::blueprint && r.group != PaneSource::Group::piece && !r.catalog.empty())
            cat_ids.push_back(r.catalog);
    NodeEditPlanner planner(
        NodeEditContext{open_->blueprint, model, port_->resolver(), &pieces_, std::move(cat_ids), focus_panel_});
    return run_graph_plan(planner.plan_add_node(req));
}

bool BuilderPane::graph_delete_nodes(const std::vector<std::string>& node_keys) {
    if (blocked()) return false;
    const NodeGraphModel model =
        build_node_graph(open_->blueprint, make_default_piece_lookup(open_->blueprint, &pieces_));
    NodeEditPlanner planner(NodeEditContext{open_->blueprint, model, port_->resolver(), &pieces_, {}, focus_panel_});
    const bool ok = run_graph_plan(planner.plan_delete_nodes(node_keys));
    if (auto* graph = graph_state(); ok && graph) {
        graph->pending_selection_clear = true;
        graph->selected_node_keys.clear();
        graph->selected_link_keys.clear();
    }
    return ok;
}

bool BuilderPane::graph_delete_selection() {
    if (blocked()) return false;
    auto* graph = graph_state();
    if (!graph) return false;
    const NodeGraphModel model =
        build_node_graph(open_->blueprint, make_default_piece_lookup(open_->blueprint, &pieces_));
    NodeEditPlanner planner(NodeEditContext{open_->blueprint, model, port_->resolver(), &pieces_, {}, focus_panel_});

    std::vector<GraphEdge> selected_edges;
    for (const auto& lkey : graph->selected_link_keys) {
        for (const auto& e : model.edges) {
            if (e.key == lkey) {
                selected_edges.push_back(e);
                break;
            }
        }
    }
    const std::vector<std::string> selected_nodes = graph->selected_node_keys;

    bool ok = false;
    if (!selected_edges.empty() && selected_nodes.empty()) {
        ok = run_graph_plan(planner.plan_disconnect_many(selected_edges));
    } else if (!selected_nodes.empty()) {
        ok = run_graph_plan(planner.plan_delete_nodes(selected_nodes));
    } else {
        return false;
    }
    if (ok) {
        graph->pending_selection_clear = true;
        graph->selected_node_keys.clear();
        graph->selected_link_keys.clear();
    }
    return ok;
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
    const bool ok = run_graph_plan(std::move(plan), "pos");
    if (own) end_gesture();
    return ok;
}

bool BuilderPane::graph_auto_layout() {
    if (blocked()) return false;
    const bool ok = run_graph_plan(plan_auto_layout(open_->blueprint));
    if (auto* graph = graph_state(); ok && graph) graph->reset_view();
    return ok;
}

bool BuilderPane::graph_set_live_state(const std::string& state_id, const nlohmann::json& value) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    cb::CommandInvocation inv;
    inv.name = "state.set";
    inv.args = {{"id", state_id}, {"value", value}};
    inv.origin = cb::CommandOrigin::ui;
    record_sent(inv);
    const cb::CommandResult r = port_->run(std::move(inv));
    if (!r.ok) return refuse(r.error);
    error_ = {};
    return true;
}

bool BuilderPane::graph_set_live_control(const std::string& control_id, const nlohmann::json& value) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    cb::CommandInvocation inv;
    inv.name = "control.set";
    inv.args = {{"id", control_id}, {"value", value}};
    inv.origin = cb::CommandOrigin::ui;
    record_sent(inv);
    const cb::CommandResult r = port_->run(std::move(inv));
    if (!r.ok) return refuse(r.error);
    error_ = {};
    return true;
}

bool BuilderPane::graph_trigger_live_control(const std::string& control_id) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    const blueprint::Control* ctl = open_->blueprint.find_control(control_id);
    if (!ctl) {
        return refuse(cb::Error(caliper_codes::kControlNotFound,
                                "The open blueprint has no control " + control_id + ".", "id"));
    }
    cb::CommandInvocation inv;
    inv.origin = cb::CommandOrigin::ui;
    if (ctl->bind == "run:pause") {
        const std::string state = graph_run_state();
        inv.name = "run.pause";
        inv.args = {{"op", state == "paused" || state == "pausing" ? "resume" : "pause"}};
    } else if (ctl->bind.rfind("action:", 0) == 0) {
        inv.name = "run.action";
        inv.args = {{"name", ctl->bind.substr(7)}};
    } else {
        return refuse(cb::Error(caliper_codes::kControlNotSettable,
                                "The control " + control_id + " cannot be triggered directly.", "id"));
    }
    record_sent(inv);
    const cb::CommandResult r = port_->run(std::move(inv));
    if (!r.ok) return refuse(r.error);
    error_ = {};
    return true;
}

}  // namespace caliper_host
