// Track row and column flow for one piece on its draw thread. The backend owns field items.
// A child area starts with empty flow. An unmatched scope end leaves the flow unchanged.
#pragma once

#include "protocol/base/thread_role.h"

#include <vector>

namespace caliper_ui {

class ImGuiFlow {
public:
    class State {
        friend class ImGuiFlow;
        struct Scope {
            bool row;
            bool has_item = false;
        };
        std::vector<Scope> scopes;
        bool same_line = false;
    };

    void begin_group(bool row);
    void end_group();
    void enter_column();
    void leave_scope();
    void same_line(float offset, float spacing);
    void before_item();
    bool in_row() const;
    bool wraps_text(bool mono) const;
    State enter_area();
    void leave_area(State parent);

private:
    caliper_host::ThreadRole thread_;
    State state_ CALIPER_GUARDED_BY(thread_);
};

}  // namespace caliper_ui
