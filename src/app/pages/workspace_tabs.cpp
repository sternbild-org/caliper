#if CALIPER_WITH_BUILDER
#include "app/pages/workspace_tabs.h"
#include "app/shell/demo_workspace.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "app/alive/alive_host.h"

#include <algorithm>

namespace caliper_host {

void ProjectTabs::refresh(const InstrumentLoader& loader, const BuiltInDemo* demo) {
    tabs_.clear();
    refreshed_ = true;
    for (int i = 0; i < loader.count(); ++i) {
        const auto& entry = loader.at(i);
        const auto id = loader.saved_id(entry);
        if (id.empty()) continue;
        caliper_ui::WindowTab tab;
        tab.id = id;
        tab.name = entry.manifest.name;
        tab.refusal = entry.status_text;
        tab.available = entry.status == InstrumentStatus::Ready || entry.status == InstrumentStatus::Active;
        tabs_.push_back(std::move(tab));
    }
    if (demo) {
        const auto& ids = demo->part_ids;
        auto position = [&](const auto& tab) { return std::find(ids.begin(), ids.end(), tab.id); };
        std::stable_sort(tabs_.begin(), tabs_.end(), [&](const auto& a, const auto& b) { return position(a) < position(b); });
    }
}

caliper_ui::TabRowRequest ProjectTabs::draw(const std::string& current, bool busy, caliper_ui::BarItems& items,
                                            const LandingScreen::SavedRows* rows, bool current_dirty, bool new_instrument) {
    for (auto& tab : tabs_) {
        const bool selected = tab.id == current;
        const auto row = rows ? rows->find(tab.id) : LandingScreen::SavedRows::const_iterator{};
        const bool listed = rows && row != rows->end();
        tab.original = listed && row->second.original;
        tab.read_only = listed && row->second.read_only;
        tab.unsaved = selected && current_dirty;
        const auto activity = caliper_alive::host_tab_activity(tab.id, selected);
        tab.unread = activity.has_unread_data;
        tab.loss = activity.loss_tooltip;
    }
    refreshed_ = false;
    return row_.draw({tabs_, current, busy, /*file_actions=*/true, new_instrument}, items);
}

std::string ProjectTabs::first_available() const {
    for (const auto& tab : tabs_)
        if (tab.available) return tab.id;
    return {};
}

bool ProjectTabs::has(const std::string& id) const {
    return std::any_of(tabs_.begin(), tabs_.end(), [&](const auto& tab) { return tab.id == id; });
}

bool ProjectTabs::available(const std::string& id) const {
    return std::any_of(tabs_.begin(), tabs_.end(), [&](const auto& tab) { return tab.id == id && tab.available; });
}

std::string ProjectTabs::ids() const {
    std::string out;
    for (const auto& tab : tabs_) out += (out.empty() ? "" : ",") + tab.id;
    return out;
}

}  // namespace caliper_host
#endif
