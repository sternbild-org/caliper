// Draw installed instruments and their inspector on the frame thread.
// The model keeps the sort and selection. The screen dispatches launches.
#pragma once

#include "app/pages/landing_instrument_model.h"
#include "app/pages/landing_navigation.h"
#include "app/pages/landing_observations.h"
#include "app/pages/landing_screen.h"
#include "runtime/instrument_host/instrument_loader.h"

#include <string>

// Borrow the same frame inputs for the initial list and any change of sort.
struct LandingInstrumentsView {
    const LandingScreen::Context& ctx;
    LandingInstrumentModel& instruments;
    LandingNavigation& navigation;
    LandingObservations& observations;
    const std::string& command;

    // The screen supplies a loader for the row lookup and rebuild.
    bool saved_unavailable(const caliper_host::InstrumentEntry& entry) const;
    void rebuild_rows() const;
    void draw_instruments() const;
    void draw_inspector() const;

private:
    using SavedRow = LandingScreen::SavedRow;
    using FileAction = LandingScreen::FileAction;

    void draw_row_status(const caliper_host::InstrumentEntry& entry, const SavedRow* saved, bool selected) const;
    void draw_file_actions(const SavedRow& row) const;
    void draw_launch_footer(int index) const;
    void draw_inspector_rows(const caliper_host::InstrumentEntry& entry) const;
};
