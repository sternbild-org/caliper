// Keep the installed instrument list and the actions that its rows request.
// The screen supplies current row IDs and dispatches each action.
#pragma once

#include "runtime/instrument_host/instrument_loader.h"

#include <functional>
#include <string>
#include <vector>

// The frame thread keeps the installed rows, selection and launch requests.
class LandingInstrumentModel {
public:
    // Column values are the table user IDs.
    enum Column { kName = 0, kId = 1, kVersion = 2, kTag = 3, kStatus = 4 };
    static bool launchable(const caliper_host::InstrumentEntry& entry);
    static bool project_instrument(const caliper_host::InstrumentLoader& loader, int index);

    const std::vector<int>& rows() const { return instrument_rows_; }
    int project_count() const { return project_instruments_; }
    int selected() const { return sel_instrument_; }
    int selected_index() const;
    void select(int index) { sel_instrument_ = index; }
    void request_selection(int index);
    void resolve_selection(const caliper_host::InstrumentLoader* loader);
    bool keep_selection(const caliper_host::InstrumentLoader* loader);
    void activate(const caliper_host::InstrumentLoader* loader);
    void clear_rows();
    bool set_sort(int column, bool descending);
    void rebuild(const caliper_host::InstrumentLoader& loader, const std::string& command,
                 const std::function<const std::string&(int)>& id_for);

    void request_launch(int index) { pending_launch_ = index; }
    void request_restart(int index) { pending_restart_ = index; }
    int take_launch();
    int take_restart();

private:
    int sel_instrument_ = -1;        // loader index of the selected instrument (Instruments)
    int pending_select_ = -2;        // select(): resolved on the next draw; -2 for none
    std::vector<int> rows_;          // visible loader indices, filtered + sorted
    std::vector<int> instrument_rows_;  // of which the installed instruments, in Instruments
    int project_instruments_ = 0;    // the open project's own instruments, which Instruments leaves out
    int sort_column_ = 3;            // Instruments sort column (TAG) ...
    bool sort_descending_ = false;   // ... and direction, from the table spec
    int pending_launch_ = -1;        // activation, run after the frame is drawn
    int pending_restart_ = -1;       // Restart, run after the frame like a launch
};
