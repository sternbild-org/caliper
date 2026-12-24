#pragma once
// The instruments of a project, as the tab row of a window shows them.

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

}  // namespace caliper_builder
