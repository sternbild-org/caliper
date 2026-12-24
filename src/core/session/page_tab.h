#pragma once
// What each window of the person shows about the project: its instruments, as the tab row shows them, its name, that
// agents run commands without a card, the computer, the link with the script, the agent, the open question about unsaved
// changes, the run to start and the run to stop. The app window makes it, and a window of the person in the browser gets
// it in the snapshot of the session (page_snapshot.h).

#include <optional>
#include <string>
#include <vector>

namespace caliper_builder {

struct PageTab {
    std::string id, name;
    std::string refusal;              // why the instrument does not open, empty for one that opens
    bool original = false;            // a bundled original
    bool unsaved = false;
    bool unread = false;              // its live sources brought data that the app window did not show yet
    std::string loss;                 // the snapshots that its sources lost, empty for none

    bool opens() const { return refusal.empty(); }
    friend bool operator==(const PageTab& a, const PageTab& b) {
        return a.id == b.id && a.name == b.name && a.refusal == b.refusal && a.original == b.original &&
               a.unsaved == b.unsaved && a.unread == b.unread && a.loss == b.loss;
    }
};

// The first instrument that opens, "" for none: the one that a window shows when it has none.
inline std::string first_available(const std::vector<PageTab>& tabs) {
    for (const PageTab& tab : tabs)
        if (tab.opens()) return tab.id;
    return {};
}

// How an item of the status bar stands, which its colors show (caliper_ui::draw_status_plate).
enum class StatusTone { off, idle, starting, ready, working, active, asking, warning, error };

// An item of the status bar that the app window words. Empty for no item.
struct PageStatus {
    std::string text;
    std::string note;   // its tooltip
    StatusTone tone = StatusTone::idle;
    friend bool operator==(const PageStatus& a, const PageStatus& b) {
        return a.text == b.text && a.note == b.note && a.tone == b.tone;
    }
};

// "Save changes to <name>?", which waits for the person before an action replaces the open instrument.
struct SaveQuestion {
    enum class State {
        waiting,   // for the workspace to open, before the app can read the open instrument
        asking,    // for the answer
        saving,
        naming,    // the app window asks for the name of an instrument that has no file of the person
    };
    std::string id;      // of this question. An answer names it, thus a late answer changes nothing.
    std::string name;    // of the instrument, empty while waiting
    State state = State::asking;
    bool copy = false;   // the instrument is a bundled original, thus Save makes a copy
    std::string error;   // why the last save failed, empty for none
    friend bool operator==(const SaveQuestion& a, const SaveQuestion& b) {
        return a.id == b.id && a.name == b.name && a.state == b.state && a.copy == b.copy && a.error == b.error;
    }
};
enum class SaveAnswer { save, dont_save, cancel };

// The run of the demo that a window offers to start: Run, or Run Again after a run ended. The press in a page sends
// run.start with this script and these arguments.
struct PageRun {
    std::string script;   // relative to the workspace, empty for no control
    std::vector<std::string> args;
    bool again = false;
    friend bool operator==(const PageRun& a, const PageRun& b) {
        return a.script == b.script && a.args == b.args && a.again == b.again;
    }
};

// The run that a window offers to stop in the place of its Run control (run_to_stop()).
struct PageStop {
    std::string run;         // its ID, empty for no control
    bool stopping = false;   // run.stop asked it to end
    friend bool operator==(const PageStop& a, const PageStop& b) { return a.run == b.run && a.stopping == b.stopping; }
};

struct PageProject {
    std::vector<PageTab> tabs;   // in the order of the tab row
    std::string workspace;       // the name of its folder
    std::string allow_all;       // for whom "Allow all" is on, as the status bar says it, empty for nobody
    std::string device;          // the accelerator of the computer
    PageStatus link;             // with the script: the device, the backend and the route
    PageStatus agent;            // of the side chat
    bool tabs_busy = false;      // the app window takes no press on a tab now, because an open or a dialog waits
    std::optional<SaveQuestion> save;
    PageRun run;
    PageStop stop;
    friend bool operator==(const PageProject& a, const PageProject& b) {
        return a.tabs == b.tabs && a.workspace == b.workspace && a.allow_all == b.allow_all && a.device == b.device &&
               a.link == b.link && a.agent == b.agent && a.tabs_busy == b.tabs_busy && a.save == b.save && a.run == b.run &&
               a.stop == b.stop;
    }
};

}  // namespace caliper_builder
