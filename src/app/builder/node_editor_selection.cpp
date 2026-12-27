// A newly added node can appear in the model after the command returns.
#include "app/builder/node_editor_selection.h"

#include <algorithm>

namespace caliper_host {

std::string NodeEditorSelection::focus_key(const std::string& focus_panel, const std::string& focus_source) {
    if (!focus_panel.empty()) return "panel:" + focus_panel;
    if (!focus_source.empty()) {
        if (focus_source.rfind("blueprint:", 0) == 0) return "source:" + focus_source.substr(sizeof "blueprint:" - 1);
        return "catalog:" + focus_source;
    }
    return {};
}

void NodeEditorSelection::reset(bool switched_doc) {
    clear_focus();
    if (switched_doc) pending_select_node.clear();
    request_clear();
}

void NodeEditorSelection::refresh(const NodeGraphModel& model) {
    if (!selected_node_key.empty() && !model.find_node(selected_node_key)) {
        last_selected_node_id = 0;
        selected_node_key.clear();
        synced_pane_focus.clear();
        pending_selection_clear = true;
    }
    selected_node_keys.erase(
        std::remove_if(selected_node_keys.begin(), selected_node_keys.end(),
                       [&](const std::string& k) { return !model.find_node(k); }),
        selected_node_keys.end());
    selected_link_keys.clear();
}

void NodeEditorSelection::request_clear() {
    pending_selection_clear = true;
    begin_snapshot();
}

void NodeEditorSelection::added(const std::string& key) {
    last_selected_node_id = 0;  // The next selection sync gives focus to the new node.
    selected_node_key = key;
    pending_select_node.clear();
}

void NodeEditorSelection::select(int id, const GraphNode* node) {
    last_selected_node_id = id;
    if (node) selected_node_key = node->key;
    else if (id == 0) selected_node_key.clear();
}

void NodeEditorSelection::clear_focus() {
    select(0, nullptr);
    synced_pane_focus.clear();
}

void NodeEditorSelection::begin_snapshot() {
    selected_node_keys.clear();
    selected_link_keys.clear();
}

}  // namespace caliper_host
