// Track row and column flow for one piece on its draw thread. The backend owns field items.
// A child area starts with empty flow. An unmatched scope end leaves the flow unchanged.
//
// A control that does not fit beside the item before it starts a new line, as `flex-wrap` does in CSS. A row, a column
// or a group has no width before it ends, thus its first item decides for the whole block. A text keeps its place: its
// length changes with the data, and the items below it must not move.
#pragma once

#include "protocol/base/thread_role.h"

#include <imgui.h>

#include <optional>
#include <vector>

namespace caliper_ui {

class ImGuiFlow {
public:
    class State {
        friend class ImGuiFlow;
        // The place beside the item before, and the place at the start of the next line.
        struct Beside {
            ImVec2 at;
            ImVec2 next_line;
            ImVec2 content_max;
        };
        struct Scope {
            bool row;
            bool has_item = false;
            bool group = false;    // A Dear ImGui group holds the items.
            bool leads = false;    // The block is the first item of the block around it.
            std::optional<Beside> beside{};
        };
        std::vector<Scope> scopes;
        std::optional<Beside> beside;    // ui.same_line() gave the place of the next item.
    };

    void begin_group(bool row);
    void end_group();
    void enter_column();
    void leave_scope();
    void same_line(float offset, float spacing);
    // `width` is the width that the item needs in its line. An item without one keeps its place.
    void before_item(float width = 0.0f);
    bool in_row() const;
    bool wraps_text(bool mono) const;
    State enter_area();
    void leave_area(State parent);

private:
    static State::Beside step_beside(float offset, float spacing);
    static void start_line(const State::Beside& beside);
    bool leads() const CALIPER_REQUIRES(thread_);
    std::optional<State::Beside> place_item() CALIPER_REQUIRES(thread_);
    void move_block() CALIPER_REQUIRES(thread_);

    caliper_host::ThreadRole thread_;
    State state_ CALIPER_GUARDED_BY(thread_);
};

}  // namespace caliper_ui
