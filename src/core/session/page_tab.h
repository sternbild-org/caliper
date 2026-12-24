#pragma once
// What the bars of each window of the person say about the project: its instruments, as the tab row shows them, its name,
// that agents run commands without a card, the computer, the link with the script and the agent. The app window makes it, and a window of the person in the browser gets
// it in the snapshot of the session (page_snapshot.h).

#include <cstdint>
#include <string>
#include <vector>

namespace caliper_builder {

struct PageTab {
    std::string id, name;
    std::string refusal;              // why the instrument does not open, empty for one that opens
    bool original = false;            // a bundled original
    bool unsaved = false;
    std::uint64_t data_version = 0;   // grows with each arrival for a live source, 0 after a new run starts
    std::string loss;                 // the snapshots that its sources lost, empty for none

    bool opens() const { return refusal.empty(); }
    friend bool operator==(const PageTab& a, const PageTab& b) {
        return a.id == b.id && a.name == b.name && a.refusal == b.refusal && a.original == b.original &&
               a.unsaved == b.unsaved && a.data_version == b.data_version && a.loss == b.loss;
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

struct PageProject {
    std::vector<PageTab> tabs;   // in the order of the tab row
    std::string workspace;       // the name of its folder
    std::string allow_all;       // for whom "Allow all" is on, as the status bar says it, empty for nobody
    std::string device;          // the accelerator of the computer
    PageStatus link;             // with the script: the device, the backend and the route
    PageStatus agent;            // of the side chat
    friend bool operator==(const PageProject& a, const PageProject& b) {
        return a.tabs == b.tabs && a.workspace == b.workspace && a.allow_all == b.allow_all && a.device == b.device &&
               a.link == b.link && a.agent == b.agent;
    }
};

}  // namespace caliper_builder
