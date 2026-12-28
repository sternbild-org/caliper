// When a catalog row becomes a blueprint source, its new key follows the selection.
#include "app/builder/builder_selection.h"

namespace caliper_host {

void BuilderSelection::select(const std::string& key, const std::string& column) {
    selected_ = key;
    selected_column_ = column;
}

void BuilderSelection::focus_panel(const std::string& id) {
    focus_panel_ = id;
    if (!id.empty()) focus_source_.clear();
}

void BuilderSelection::focus_source(const std::string& key) {
    focus_source_ = key;
    if (!key.empty()) focus_panel_.clear();
}

void BuilderSelection::clear_focus() {
    focus_panel_.clear();
    focus_source_.clear();
}

const std::string* BuilderSelection::proposed_id(const std::string& key) const {
    const auto it = pending_ids_.find(key);
    return it == pending_ids_.end() ? nullptr : &it->second;
}

void BuilderSelection::propose(const std::string& key, const std::string& id) {
    pending_ids_[key] = id;
}

void BuilderSelection::added(const std::string& catalog, const std::string& id) {
    pending_ids_.erase(catalog);
    renamed(catalog, id);
    if (focus_source_ == catalog) focus_source_ = "blueprint:" + id;
}

void BuilderSelection::renamed(const std::string& old, const std::string& id) {
    if (selected_ == old) selected_ = "blueprint:" + id;
}

void BuilderSelection::replaced(const std::string& old, const std::string& id) {
    pending_ids_.erase(old);
    if (selected_ == old) select("blueprint:" + id, {});
}

}  // namespace caliper_host
