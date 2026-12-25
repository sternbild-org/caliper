#pragma once
// The open project's instrument tabs, at the top of its workspace page: one tab per saved instrument of the workspace, in
// Projects' order (a demo's parts in the demo's order). caliper_ui::TabRow draws them.

#include "app/pages/landing_screen.h"
#include "runtime/ui/window_bars.h"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace caliper_host {

class InstrumentLoader;
struct BuiltInDemo;

class ProjectTabs {
public:
    void refresh(const InstrumentLoader& loader, const BuiltInDemo* demo);
    // Reads the marks of this frame. `rows` has the saved instruments (original, read-only), null while they load.
    // `unsaved` is the open instrument when it has unsaved changes, the only one that can have them, else "".
    // `shown` is the instrument whose page the app window draws, null while it draws another page, such as Home.
    void mark(const LandingScreen::SavedRows* rows, const std::string& unsaved, const std::string* shown);
    // The list that the session publishes (Session::set_page_project), as the row of this window shows it.
    const std::vector<caliper_builder::PageTab>& list() const { return tabs_; }
    // The row, when the project has an instrument.
    caliper_ui::TabRowRequest draw(const std::string& current, bool busy, caliper_ui::BarItems& items, bool new_instrument);
    // Whether the project has no saved instrument, so its page says so.
    bool empty() const { return tabs_.empty(); }
    // The marks of a tab as the last draw showed them (the hidden input driver's `tab marks`).
    std::string marks(const std::string& id) const { return row_.marks(id); }
    const std::string& hovered_item() const { return row_.hovered_item(); }
    // A catalog refresh can precede the first draw of the new row.
    bool layout_pending() const { return refreshed_ || row_.layout_pending(); }
    // Whether the strip has a tab of that workspace id, and the tabs' ids in
    // their order, joined by commas (the driver's `tabs`).
    bool has(const std::string& id) const;
    // The tab of `id` opens: its instrument loaded (READY or ACTIVE). A tab
    // that does not load is disabled, with its reason in the tooltip.
    bool available(const std::string& id) const;
    std::string ids() const;

private:
    std::vector<caliper_builder::PageTab> tabs_;
    std::set<std::string> read_only_;
    // The data that the app window showed of each instrument (TabActivity::data_version). Each window marks a tab with
    // newer data, thus a browser page that opens later has the same dots. The first page of the project takes the data of
    // each tab as shown, thus only a later arrival gives a dot.
    std::map<std::string, std::uint64_t> shown_data_;
    caliper_ui::TabRow row_;
    bool refreshed_ = false;
};

}  // namespace caliper_host
