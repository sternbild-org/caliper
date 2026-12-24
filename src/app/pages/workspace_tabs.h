#pragma once
// The open project's instrument tabs, at the top of its workspace page: one tab per saved instrument of the workspace, in
// Projects' order (a demo's parts in the demo's order). caliper_ui::TabRow draws them.

#include "app/pages/landing_screen.h"
#include "runtime/ui/window_bars.h"

#include <string>
#include <vector>

namespace caliper_host {

class InstrumentLoader;
struct BuiltInDemo;

class ProjectTabs {
public:
    void refresh(const InstrumentLoader& loader, const BuiltInDemo* demo);
    // The row, when the project has an instrument. `rows` are the marks of the saved instruments (original, read-only),
    // null while they load. `current_dirty`: the open instrument has unsaved changes, the only one that can have them.
    caliper_ui::TabRowRequest draw(const std::string& current, bool busy, caliper_ui::BarItems& items,
                                   const LandingScreen::SavedRows* rows, bool current_dirty, bool new_instrument);
    // Whether the project has no saved instrument, so its page says so.
    bool empty() const { return tabs_.empty(); }
    // The first tab that opens, "" for none: the one a project opens on when
    // its session had none open.
    std::string first_available() const;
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
    std::vector<caliper_ui::WindowTab> tabs_;
    caliper_ui::TabRow row_;
    bool refreshed_ = false;
};

}  // namespace caliper_host
