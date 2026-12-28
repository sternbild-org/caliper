// BuilderBindings computes the rows and choices for each panel slot on the frame thread.
// The pane invalidates the choices after a change and submits the selected value.
#pragma once

#include "app/builder/builder_pane_edits.h"
#include "app/builder/builder_plan.h"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace caliper_host {

// A slot's row in Properties: one per slot, and for series.y one per
// binding and one more to add a line.
struct PaneBindingRow {
    std::string slot;
    size_t index = 0;
    bool required = false;
    bool list = false;
    bool add = false;        // the row that adds a binding to a list slot
    std::string binding;     // "" when unbound
};

// A binding a slot can take, and whether it fits.
struct PaneBindingChoice {
    std::string binding;     // "metrics.loss"; "" unbinds
    std::string source;      // the blueprint source
    std::string column;      // "" for the whole source
    bool fits = false;
    std::string message;     // why it does not fit, from the validator
};

class BuilderBindings {
public:
    static std::vector<PaneBindingRow> rows(const caliper_builder::blueprint::Panel* panel);
    static nlohmann::json value(const caliper_builder::blueprint::Panel& panel, const std::string& slot,
                                size_t index, const std::string& binding);
    const std::vector<PaneBindingChoice>& choices(const std::string& focus, const std::string& slot, size_t index,
        const caliper_builder::blueprint::Panel* panel, const caliper_builder::blueprint::Blueprint* open,
        const std::map<std::string, PaneShape>& shapes, const BuilderPort& port);
    void clear() { choices_.clear(); }

private:
    std::map<std::string, std::vector<PaneBindingChoice>> choices_;
};

}  // namespace caliper_host
