#pragma once
// The tab row at the top of a window. The app window draws it with this code.
// The input is plain data: each window reads it from its own state or from the frame snapshot. The output is the one
// request of the draw, and the caller runs it. A caller draws only the actions that it can run.

#include <imgui_internal.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace caliper_ui {

// The controls that this frame drew, by name.
using BarItems = std::map<std::string, ImRect>;

struct WindowTab {
    std::string id, name;
    std::string refusal;       // why the instrument does not open, for a tab that is not available
    bool available = true;
    bool original = false;     // a bundled original, which its tooltip says
    bool read_only = false;    // no Rename and no Remove
    bool unsaved = false;
    bool unread = false;       // data arrived that this window did not show yet
    std::string loss;          // the snapshots that the tab lost, for its tooltip, empty when it lost none
};

// The marks after the name of a tab: a dot for data that the window did not show yet, a diamond for lost snapshots.
struct TabMarks {
    bool unread = false, loss = false;
    bool any() const { return unread || loss; }
};
float tab_marks_width(const TabMarks& marks);
void draw_tab_marks(ImDrawList* dl, const ImRect& tab, float label_end_x, const TabMarks& marks);

enum class TabAction { open_copy, duplicate, rename, remove };

struct TabRowInput {
    const std::vector<WindowTab>& tabs;
    const std::string& current;
    bool busy = false;               // a change of the instrument runs: no tab takes a press
    bool file_actions = false;       // the menu of a tab
    bool new_instrument = false;     // the plus at the end of the row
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

}  // namespace caliper_ui
