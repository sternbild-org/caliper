// NodeEditorSelection tracks selected keys, pane focus and the next selection on the frame thread.
// The view applies requests to ImNodes. The selection needs no window or ImGui context.
#pragma once

#include "app/builder/node_editor_model.h"

#include <string>
#include <vector>

namespace caliper_host {

class NodeEditorSelection {
public:
    const std::string& node() const { return selected_node_key; }
    const std::vector<std::string>& nodes() const { return selected_node_keys; }
    const std::vector<std::string>& links() const { return selected_link_keys; }
    const std::string& pending() const { return pending_select_node; }
    const std::string& focus() const { return synced_pane_focus; }
    int last_id() const { return last_selected_node_id; }
    bool needs_clear() const { return pending_selection_clear; }

    static std::string focus_key(const std::string& panel, const std::string& source);
    void reset(bool switched_doc);
    void refresh(const NodeGraphModel& model);
    void request_clear();
    void cleared() { pending_selection_clear = false; }
    void request_node(const std::string& key) { pending_select_node = key; }
    void added(const std::string& key);
    void select(int id, const GraphNode* node);
    void sync_focus(const std::string& focus) { synced_pane_focus = focus; }
    void clear_focus();
    void begin_snapshot();
    void add_node(const std::string& key) { selected_node_keys.push_back(key); }
    void add_link(const std::string& key) { selected_link_keys.push_back(key); }

private:
    bool pending_selection_clear = false;
    int last_selected_node_id = 0;
    std::string selected_node_key;
    std::vector<std::string> selected_node_keys;
    std::vector<std::string> selected_link_keys;
    std::string synced_pane_focus;
    std::string pending_select_node;
};

}  // namespace caliper_host
