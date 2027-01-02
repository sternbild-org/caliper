#pragma once
// The tab row and the page bar at the top of a window, and the items of the status bar at its bottom. Each window that
// has them draws them with this code.
// The input is plain data: each window reads it from its own state or from the frame snapshot. The output is the one
// request of the draw, and the caller runs it. A caller draws only the actions that it can run.

#include "runtime/ui/sternbild_theme.h"
#include <core/session/page_tab.h>

#include <imgui_internal.h>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace caliper_ui {

// Home starts with the status of the instrument. A tab reports only the marks.
inline constexpr char kUnsavedMark[] = "unsaved";

inline void append_instrument_marks(std::string& text, bool original, bool unsaved) {
    const auto append = [&](const char* mark) {
        if (!text.empty()) text += " · ";
        text += mark;
    };
    if (original) append("Original");
    if (unsaved) append(kUnsavedMark);
}

// The controls that this frame drew, by name.
using BarItems = std::map<std::string, ImRect>;

// The marks after the name of a tab: a dot for data that the window did not show yet, a diamond for lost snapshots.
struct TabMarks {
    bool unread = false, loss = false;
    bool any() const { return unread || loss; }
};
float tab_marks_width(const TabMarks& marks);
void draw_tab_marks(ImDrawList* dl, const ImRect& tab, float label_end_x, const TabMarks& marks);

enum class TabAction { open_copy, duplicate, rename, remove };

struct TabRowInput {
    const std::vector<caliper_builder::PageTab>& tabs;
    const std::string& current;
    bool busy = false;               // a change of the instrument runs: no tab takes a press
    bool file_actions = false;       // the menu of a tab
    bool new_instrument = false;     // the plus at the end of the row
    const std::set<std::string>* read_only = nullptr;   // the instruments whose menu has no Rename and no Remove
    const char* new_instrument_key = "";   // the key of the plus on this platform, empty where it has none
};

struct TabRowRequest {
    std::string open;                    // a tab to open
    std::optional<TabAction> action;     // an action from the menu of a tab ...
    std::string action_id;               // ... on this instrument
    bool new_instrument = false;
};

// One tab for each instrument, as the tab rows of VS Code, JetBrains and Chrome. The row keeps the selection that ImGui
// shows equal to the current tab.
class TabRow {
public:
    TabRowRequest draw(const TabRowInput& input, BarItems& items);
    // The marks of a tab as the last draw showed them: "Original", "unsaved" or both, joined by a dot.
    std::string marks(const std::string& id) const;
    // The visible, enabled tab under the pointer in the last draw.
    const std::string& hovered_item() const { return hovered_item_; }
    // ImGui moves the rectangles of new tabs, and of a row that scrolls, after the draw.
    bool layout_pending() const { return layout_pending_; }

private:
    std::map<std::string, std::string> marks_;
    std::vector<std::string> last_ids_;
    std::string last_current_, hovered_item_;
    bool layout_pending_ = false;
    bool sync_selection_ = true;
};

struct BarAction {
    std::string name;      // of the control, as "page:home"
    std::string label;
    std::string key;       // the shortcut, which the tooltip shows
    std::string note;      // what the tooltip adds, such as the reason of a disabled action
    bool enabled = true;
    bool primary = false;  // the filled button
    bool on = false;       // the bronze outline of an open pane or a mode
    // Another action was in this place before the last press, as with Run and Stop. The second click of a double click on
    // that one is no press of this one.
    bool takes_turns = false;
};
// Draws one action at `place`. True when this frame has its press.
bool draw_bar_action(const BarAction& action, ImRect& place);
float bar_action_width(const BarAction& action);
// Lock Layout. Only a window that shows an instrument has it enabled.
BarAction lock_layout_action(bool locked, bool enabled);
// Run, or Run Again after a run ended, "page:run". Its press starts the run of PageRun.
BarAction run_action(bool again);
// Stop in the place of Run, "page:stop". Its press submits run.stop for PageStop::run.
std::optional<BarAction> stop_action(const caliper_builder::PageStop& stop);

// Content that its owner draws in the bar, such as the command input. `room` is the width that it has.
struct BarContent {
    float width = 0.0f;
    std::function<void(float room, bool in_popup)> draw;
};

struct PageBarInput {
    std::vector<BarAction> leading;            // at the left
    std::string title;                         // the page, when no tab names it. It goes first when the bar is narrow.
    std::optional<BarContent> command_input;   // it takes the place of the title
    std::optional<BarContent> group;           // the builder's buttons
    std::vector<BarAction> actions;            // at the right. A narrow bar has them in one menu.
    bool stays = false;                        // it keeps its place without an item, because its items come and go
    // The hidden input driver of the app is the only user. It reads the ID and the hover state of the last item of ImGui,
    // thus the bar calls this after the draw of each control.
    std::function<void(const std::string& name)> drawn = {};
};

struct PageBarRequest {
    std::string action;          // the name of the pressed action, empty for none
    bool group_hidden = false;   // the group is in the closed menu, thus nothing drew it
};

// A bar without an item does not draw, and the parts below it get its space, except when it stays.
PageBarRequest draw_page_bar(const PageBarInput& input, BarItems& items);

// What an item of the status bar says, in the order in which the items go when the bar is narrow. The facts that do not
// change while a person works go first. The items that ask the person to act go last, and after them the one that says
// that an agent does not ask.
enum class StatusFact {
    sources,       // or the views of the Live page
    panels,
    workspace,     // or the process of the script on the Live page
    renderer,
    device,
    layout,        // the layout is locked, which the page bar also shows
    address,       // of Caliper API
    browser,       // what the browser page shows
    measurement,   // of the page, such as the frame rate or the count of jobs
    agent,
    connection,    // with the script
    page,          // the connection of a browser page with the app
    unsaved,
    run,           // or the session of the Live page
    notice,        // why something on the page does not start or is slow
    refusal,
    permission,    // agents run commands without a card, which the window shows as long as it shows any item
};

struct StatusItem {
    StatusFact fact;
    std::string text;
    std::string note = {};       // its tooltip
    std::string name = {};       // of the control or the item, as "status:builder-error", empty when nothing reads its place
    ImU32 color = sternbild::col::secondary;
    float width = 0.0f;          // of an item that its owner draws ...
    std::function<ImRect()> draw = {};   // ... in place of the text
};

// An item with a frame and a mark, whose colors say how it stands. Nothing draws without a text.
ImRect draw_status_plate(const caliper_builder::PageStatus& status);
StatusItem status_plate_item(StatusFact fact, caliper_builder::PageStatus status, std::string name);

StatusItem renderer_item(std::string name);         // "Metal" of the app window, "WebGPU" of a browser page
StatusItem allow_all_item(std::string agents);      // PageProject::allow_all

// What the status bar says about the instrument of its window.
struct InstrumentFacts {
    std::string workspace;   // the name of its folder, empty for a window that does not get it
    struct Shown {
        std::size_t panels = 0, sources = 0;
        bool layout_locked = false, unsaved = false;
    };
    std::optional<Shown> shown;   // absent before the window has a blueprint
};
void add_instrument_items(std::vector<StatusItem>& items, const InstrumentFacts& facts);

// Draws the items in their order in one status bar. Each item shows whole or not at all, because a cut fact can state
// another one. The place of an item does not depend on StatusFact.
void draw_status_items(const std::vector<StatusItem>& items, BarItems& drawn);

}  // namespace caliper_ui
