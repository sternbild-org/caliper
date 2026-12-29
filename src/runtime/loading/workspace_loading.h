// ProjectLoading tracks the progress of an instrument load and the status of its run.
#pragma once

#include "runtime/loading/load_progress.h"
#include <optional>
#include <string>
#include <filesystem>
#include <string_view>

struct ImRect;
namespace caliper_builder {
struct RunReadout;
namespace blueprint { struct Blueprint; }
}

namespace caliper_host {

struct InstrumentGuide {
    const char* title;
    const char* question;
    const char* use;
};

const InstrumentGuide* mnist_instrument_guide(std::string_view id);

// What the page's session supplies to report(): whether the page has a session and a blueprint, and while
// the attached script compiles the blueprint's programs, how many of them it compiled.
struct LoadFacts {
    bool session = false;
    std::optional<caliper::LoadUnits> shaders;
};

// The page owns one load. A canceled selection never replaces a completed load's durations.
//
// The app's blueprint page and Caliper Web's instrument page (web/wasm/src/page_runtime.cpp) draw the
// same surfaces with it: workspace_loading_surfaces.cpp holds what both compile, and workspace_loading.cpp
// the parts that read the app's session and its data folder.
class ProjectLoading {
public:
    // The app only: the durations of the instrument's last load, from the app's data folder.
    void select(const std::string& workspace, const std::string& instrument);
    // The app only: end() and record the durations of a complete load.
    void finish(bool complete);
    // Ends the load; the durations to record when the load was a real, complete one that select() named.
    std::optional<LoadProgress::Durations> end(bool complete);
    std::optional<LoadSurface> settle_scan();
    LoadSurface report(caliper::LoadStage stage, const LoadFacts& facts, const std::optional<LoadSurface>& status = {});
    bool replacing_run(const caliper_builder::RunReadout* run) const;
    // The app's note for a demo whose run was not started, such as a changed script; "" for none. While it is
    // set and no run is attached, run_status() gives it as the page notice in the panels' place.
    void set_notice(const std::string& title, const std::string& notice) { notice_title_ = title; notice_ = notice; }
    // The surface of a run that is not started, paused, ended or disconnected, from the state of the run that the page waits
    // for and whether a script is attached.
    // `failure` is why a failed run ended.
    std::optional<LoadSurface> run_status(const std::string& state, bool attached, const std::string& failure = {});
    // The state to give to run_status(): the readout's, or `load_state` of the snapshot while the readout says only that
    // a stream is connected.
    static const std::string& shown_state(const caliper_builder::RunReadout* run, const std::string& load_state);
    // Whether the last run_status() was of a run that failed with no script attached. No source of the page can wait
    // for that run, thus the panels without data show the same status.
    bool run_failed() const { return run_failed_; }
    // Whether a blueprint reads a live source, the only case where the page shows the run's status.
    static bool live_sources(const caliper_builder::blueprint::Blueprint& blueprint);
    static void cover(const ImRect& area, const LoadSurface& surface, const InstrumentGuide* guide = nullptr);
    static void strip(ImRect& area, const LoadSurface* status, const caliper_builder::RunReadout* run);

private:
    std::filesystem::path file_;
    LoadProgress::Durations previous_durations_{};
    std::optional<LoadProgress> progress_;
    bool record_selection_ = false;
    bool real_load_ = false;
    bool had_attachment_ = false;
    std::string notice_title_;
    std::string notice_;
    bool starting_ = false;
    bool run_failed_ = false;
    bool scan_pending_ = false;
    std::optional<std::int64_t> wait_step_;
};

}  // namespace caliper_host
