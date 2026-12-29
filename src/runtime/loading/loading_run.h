// LoadingRun supplies the same run status to all loading cards on a page.
#pragma once

#include "runtime/loading/load_progress.h"
#include "runtime/loading/step_rate.h"
#include <core/session/run_control.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace caliper_live { class Attachment; }

namespace caliper_host {

class InstrumentLoader;

using caliper_builder::RunReadout;
using caliper_builder::RunSample;

// `demo_state` is the state of a demo run that is not attached: "starting", caliper::kRunNotStarted, "failed", or empty.
// `failure` is why that run, or the attached run whose stream ended, failed.
//
// All loading cards drawn for this page share the attached run's state.
// Read it at most once per frame when the page shares the desktop run.
// The current page can supply a replacement surface for its loading cards.
// `page_state` is the state that ProjectLoading::run_status() gets for the line above the panels. A run of the app
// keeps it when no script is attached.
class LoadingRun {
public:
    explicit LoadingRun(caliper_builder::RunControl* run, std::string page_state = {},
                        std::optional<LoadSurface> instead = {})
        : run_(run), page_state_(std::move(page_state)), instead_(std::move(instead)), previous_(current_) {
        current_ = this;
    }
    // The browser page: the run and its readout, both from the frame snapshot.
    LoadingRun(caliper_builder::RunControl* run, std::string page_state, std::optional<LoadSurface> instead,
               const std::optional<RunReadout>& readout)
        : LoadingRun(run, std::move(page_state), std::move(instead)) {
        frame_ = true;
        readout_ = readout;
        if (readout) {
            step_ = readout->step;
            rate_ = readout->rate;
        }
    }
    // A published page borrows the state for this draw. The enclosing desktop
    // scope still supplies the demo readout and the instrument catalog.
    LoadingRun(const std::optional<caliper_builder::RunState>& state, std::string page_state)
        : LoadingRun(nullptr, std::move(page_state)) {
        if (state) published_ = &*state;
    }
    // The app window. `rate` keeps the arrivals of the step from frame to frame.
    LoadingRun(caliper_builder::RunControl* run, const caliper_live::Attachment& attachment,
               bool mnist_project, bool demo_attachment, std::string_view demo_state = {}, std::string failure = {},
               StepRate* rate = nullptr, const InstrumentLoader* instruments = nullptr);
    ~LoadingRun() { current_ = previous_; }
    LoadingRun(const LoadingRun&) = delete;
    LoadingRun& operator=(const LoadingRun&) = delete;

    // The state of the page's run, with or without an attached script. A script that ended without a last message keeps
    // its old state. The frame's readout and the page know of that end.
    static std::string_view state() {
        if (const auto* frame = readout()) return frame->state;
        if (current_ && !current_->page_state_.empty()) return current_->page_state_;
        const auto* run = snapshot();
        return run ? std::string_view(run->state) : std::string_view();
    }
    static bool attached() {
        const auto* run = snapshot();
        return run && run->attached;
    }

    // What the page's run means for a source without data.
    static caliper::RunPhase phase() { return caliper::run_phase(attached(), state()); }

    // The published frame can hold a newer step than the readout that this scope gave to it, because data can arrive
    // between the two. The app window then shows the step of the frame, as the browser page does.
    void show_step_of(const std::optional<RunReadout>& published) {
        if (!published || !published->step || !readout_ || !readout_->step) return;
        step_ = readout_->step = published->step;
    }

    // The page's own status in place of each loading card, as for a run that failed before it sent data.
    void show_instead(LoadSurface surface) { instead_ = std::move(surface); }
    static const LoadSurface* instead() { return current_ && current_->instead_ ? &*current_->instead_ : nullptr; }

    static const caliper_builder::RunState* snapshot() {
        if (!current_ || !current_->run_) return current_ ? current_->published_ : nullptr;
        auto* scope = page_frame();
        if (!scope || scope->run_ != current_->run_) scope = current_;
        if (!scope->state_) scope->state_ = scope->run_->state();
        return &*scope->state_;
    }

    static const RunReadout* readout() {
        const auto* frame = page_frame();
        return frame && frame->readout_ ? &*frame->readout_ : nullptr;
    }

    // The step of the attached run, computed one time for each frame. The readout has the same value, except while it
    // describes a different run, such as one that starts or failed before it was attached.
    static std::optional<std::int64_t> step() {
        const auto* frame = page_frame();
        return frame ? frame->step_ : std::nullopt;
    }

    // The rate of the attached run, with the same rule as its step.
    static std::optional<double> rate() {
        const auto* frame = page_frame();
        return frame ? frame->rate_ : std::nullopt;
    }

    // Why the readout's run failed, in the words of the app window (RunFailure::app). The browser page has none.
    static std::string failure() {
        const auto* frame = page_frame();
        return frame ? frame->failure_ : std::string();
    }

    // The app owns the catalog. A rescan can replace its entries between draws.
    static const InstrumentLoader* instruments() {
        const auto* frame = page_frame();
        return frame ? frame->instruments_ : nullptr;
    }

private:
    // The scope of the whole window, which owns the readout.
    static LoadingRun* page_frame() {
        auto* frame = current_;
        while (frame && !frame->frame_) frame = frame->previous_;
        return frame;
    }

    caliper_builder::RunControl* run_;
    const caliper_builder::RunState* published_ = nullptr;
    std::string page_state_;
    std::optional<LoadSurface> instead_;
    LoadingRun* previous_;
    std::optional<caliper_builder::RunState> state_;
    std::optional<RunReadout> readout_;
    std::optional<std::int64_t> step_;
    std::optional<double> rate_;
    std::string failure_;
    bool frame_ = false;
    const InstrumentLoader* instruments_ = nullptr;
    inline static thread_local LoadingRun* current_ = nullptr;
};

}  // namespace caliper_host
