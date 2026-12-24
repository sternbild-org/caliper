#pragma once
// The instruments of the blueprint runtime (design/instruments.md): what the
// runtime needs from the app to draw blueprint version 1, and the seam where the
// runtime's layout hands a control leaf to the code that draws it.
//
// The runtime lays a control out as a leaf of the layout, like a panel, and
// calls draw_blueprint_control() for it inside the leaf's rectangle. A control
// never changes the run or the session itself: each edit becomes a command in
// the outbox of BlueprintLiveHost, and the host of the runtime carries it to
// its own command path. The session pushes one `control` event when the person
// finishes an edit: at the end of a slider's drag or typed entry, and at a
// button's click. A scene panel pushes its picks and selections as `pick` and
// `select` events with its panel id through BlueprintLiveHost.
//
// Threads: everything here runs on the frame thread, as the runtime does.
//
// The blueprint runtime and its layout call these functions, and blueprint_controls.cpp
// defines them.
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <core/commands/command.h>
#include <core/session/event.h>
#include <core/session/history.h>
#include <core/session/page_snapshot.h>
#include <core/session/resolve.h>
#include <core/session/run_control.h>
#include <core/session/values.h>
#include <core/blueprint/control.h>

#include <imgui.h>
#include <imgui_internal.h>   // ImRect

#include <optional>
#include <string>
#include <vector>

namespace caliper_host {

// What the app gives the runtime for instruments. Either pointer may be null:
// without events nothing is pushed, and without a run control a control
// bound to the script shows that no script is attached.
struct BlueprintLiveHost {
    caliper_builder::EventSink* events = nullptr;      // the session's EventRing
    caliper_builder::RunControl* run = nullptr;        // the app's run control
    // design/instrument-interface.md: the session's values of controls,
    // state, picks and the cursor, its kept steps, and the blueprint shown. Null
    // when the app has no session; references then read their defaults.
    caliper_builder::ValueStore* values = nullptr;
    caliper_builder::StepHistorySource* history = nullptr;
    const caliper_builder::blueprint::Blueprint* blueprint = nullptr;
    caliper_builder::DataSources* sources = nullptr;
    // The newest evaluation fields already drawn for this instrument and cursor.
    BoundEvaluationFields* bound_evaluations = nullptr;
    bool hold_evaluations = false;
    // The commands that the controls of this draw made, in the order of the clicks. The runtime owns
    // the list and its host takes it after the draw (take_control_commands), because only the host
    // knows where its command path is: a queue in the app, and no queue at all in a browser page.
    // Null draws controls that send nothing.
    std::vector<caliper_builder::CommandInvocation>* commands = nullptr;
    // Controls of an open instrument read the same version as its panels.
    const caliper_builder::PageFrame* frame = nullptr;
    // The cursor that the window asked for, until the frame includes the request.
    std::optional<caliper_builder::CursorState> asked_cursor;

    // The cursor that the window has: its next request starts from it.
    caliper_builder::CursorState window_cursor() const {
        if (asked_cursor) return *asked_cursor;
        return frame ? frame->cursor : history ? history->cursor() : caliper_builder::CursorState{};
    }
    caliper_builder::RunState run_state() const {
        if (frame) return frame->run_state.value_or(caliper_builder::RunState{});
        return run ? run->state() : caliper_builder::RunState{};
    }
};

// Applies a control's command where no session is present: the browser page and the gesture replay
// each own a copy of the values, thus `control.set` changes that copy. Each other command acts on
// the run of the app, which these hosts only show, and answers command.not_available.
caliper_builder::CommandResult apply_local_control(const caliper_builder::CommandInvocation& command,
                                                   caliper_builder::ValueStore* values,
                                                   caliper_builder::EventSink* events);

// The outbox carries the fields of the displayed frame. A private page records its own picks.
void record_blueprint_pick(const std::string& panel, const caliper_builder::Event& pick, BlueprintLiveHost& host);

// The height that a control of this kind takes in a vertical split: one row
// of the look's type with its padding. The layout gives a control leaf this
// height and the panels the rest.
float blueprint_control_height(const caliper_builder::blueprint::Control& control, const BlueprintLook& look);

// An action button shows its title, or its id if no title exists, then
// "· queued" or "· running" while the action waits or runs.
// The action target appears only in the tooltip.
// A button bound to run:pause reads "Pause", or "Resume" when the run is paused.
// Why the controls that bind the run (the Pause and Resume button, the action buttons) cannot act now, or "". For
// tests; the draw uses the same function.
std::string blueprint_run_control_disabled_reason(const BlueprintLiveHost& host, const caliper_builder::RunState& state);

std::string blueprint_button_disabled_reason(const caliper_builder::blueprint::ControlTarget& target,
                                             const caliper_builder::RunState& state);
std::string blueprint_button_label(const caliper_builder::blueprint::Control& control, const caliper_builder::RunState& state);

// Draws one control into `rect` of the current window: its title and its
// widget, with the value it reads from the run control (param:), the state of
// the run (run:pause) or the value it holds (value). Returns true when the
// person changed it in this frame; the change has then been sent. The control
// event goes to the ring once, in the frame where the edit ends.
bool draw_blueprint_control(const caliper_builder::blueprint::Control& control, const ImRect& rect, const BlueprintLook& look,
                       BlueprintLiveHost& host);

}  // namespace caliper_host
