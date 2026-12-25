#if CALIPER_WITH_BUILDER
#include "app/platform/shortcuts.h"
#include "app/pages/workspace_tabs.h"
#include "app/shell/demo_workspace.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "app/alive/alive_host.h"

#include <algorithm>
#include <iterator>

namespace caliper_host {

void ProjectTabs::refresh(const InstrumentLoader& loader, const BuiltInDemo* demo) {
    tabs_.clear();
    refreshed_ = true;
    for (int i = 0; i < loader.count(); ++i) {
        const auto& entry = loader.at(i);
        const auto id = loader.saved_id(entry);
        if (id.empty()) continue;
        caliper_builder::PageTab tab;
        tab.id = id;
        tab.name = entry.manifest.name;
        if (entry.status != InstrumentStatus::Ready && entry.status != InstrumentStatus::Active) tab.refusal = entry.status_text;
        tabs_.push_back(std::move(tab));
    }
    if (demo) {
        const auto& ids = demo->part_ids;
        auto position = [&](const auto& tab) { return std::find(ids.begin(), ids.end(), tab.id); };
        std::stable_sort(tabs_.begin(), tabs_.end(), [&](const auto& a, const auto& b) { return position(a) < position(b); });
    }
    for (auto it = shown_data_.begin(); it != shown_data_.end();) it = has(it->first) ? std::next(it) : shown_data_.erase(it);
}

void ProjectTabs::mark(const LandingScreen::SavedRows* rows, const std::string& unsaved, const std::string* shown) {
    read_only_.clear();
    for (auto& tab : tabs_) {
        const auto row = rows ? rows->find(tab.id) : LandingScreen::SavedRows::const_iterator{};
        const bool listed = rows && row != rows->end();
        tab.original = listed && row->second.original;
        if (listed && row->second.read_only) read_only_.insert(tab.id);
        tab.unsaved = !unsaved.empty() && tab.id == unsaved;
        auto activity = caliper_alive::host_tab_activity(tab.id);
        if (shown) {
            auto& showed = shown_data_.try_emplace(tab.id, activity.data_version).first->second;
            // A lower version belongs to a new run.
            if (tab.id == *shown || activity.data_version < showed) showed = activity.data_version;
        }
        const auto showed = shown_data_.find(tab.id);
        tab.unread = showed != shown_data_.end() && activity.data_version > showed->second;
        tab.loss = std::move(activity.loss);
    }
}

caliper_ui::TabRowRequest ProjectTabs::draw(const std::string& current, bool busy, caliper_ui::BarItems& items,
                                            bool new_instrument) {
    refreshed_ = false;
    return row_.draw({tabs_, current, busy, /*file_actions=*/true, new_instrument, &read_only_, shortcuts::kNewInstrumentKey},
                     items);
}

bool ProjectTabs::has(const std::string& id) const {
    return std::any_of(tabs_.begin(), tabs_.end(), [&](const auto& tab) { return tab.id == id; });
}

bool ProjectTabs::available(const std::string& id) const {
    return std::any_of(tabs_.begin(), tabs_.end(), [&](const auto& tab) { return tab.id == id && tab.opens(); });
}

std::string ProjectTabs::ids() const {
    std::string out;
    for (const auto& tab : tabs_) out += (out.empty() ? "" : ",") + tab.id;
    return out;
}

}  // namespace caliper_host
#endif
