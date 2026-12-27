// BuilderSelection tracks the selected row, focus and proposed source names on the frame thread.
// The pane checks the blueprint and clears caches when the selection changes.
#pragma once

#include <map>
#include <string>

namespace caliper_host {

class BuilderSelection {
public:
    const std::string& row() const { return selected_; }
    const std::string& column() const { return selected_column_; }
    const std::string& panel() const { return focus_panel_; }
    const std::string& source() const { return focus_source_; }
    const std::string& page_focus() const { return synced_focus_; }
    const std::string& sync_page() { return synced_focus_ = focus_panel_; }
    void select(const std::string& key, const std::string& column);
    void focus_panel(const std::string& id);
    void focus_source(const std::string& key);
    void clear_focus();
    const std::string* proposed_id(const std::string& key) const;
    void propose(const std::string& key, const std::string& id);
    void added(const std::string& catalog, const std::string& id);
    void renamed(const std::string& old, const std::string& id);
    void replaced(const std::string& old, const std::string& id);

private:
    std::string selected_, selected_column_;
    std::string focus_panel_, focus_source_;
    std::string synced_focus_;   // the page's focus as draw() last left it
    std::map<std::string, std::string> pending_ids_;   // a catalog row's id before it is added
};

}  // namespace caliper_host
