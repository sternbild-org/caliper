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

bool BuilderPane::graph_set_live_state(const std::string& state_id, const nlohmann::json& value) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    cb::CommandInvocation inv;
    inv.name = "state.set";
    inv.args = {{"id", state_id}, {"value", value}};
    inv.origin = cb::CommandOrigin::ui;
    return submit_input(std::move(inv));
}

bool BuilderPane::graph_set_live_control(const std::string& control_id, const nlohmann::json& value) {
    if (!port_->ready()) return refuse(cb::Error(caliper_codes::kBuilderBusy, "A loader is running.", ""));
    if (!open_) return refuse(cb::Error(caliper_codes::kBlueprintNoOpenBlueprint, "No blueprint is open.", ""));
    cb::CommandInvocation inv;
    inv.name = "control.set";
    inv.args = {{"id", control_id}, {"value", value}};
    inv.origin = cb::CommandOrigin::ui;
    return submit_input(std::move(inv));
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
    const auto live = graph_live_snapshot();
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
        return refuse(cb::Error(caliper_codes::kControlNotSettable,
                                "The control " + control_id + " cannot be triggered directly.", "id"));
    }
    return submit_input(std::move(inv));
}

}  // namespace caliper_host
