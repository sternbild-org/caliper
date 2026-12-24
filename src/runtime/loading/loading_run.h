#pragma once

#include "runtime/loading/load_progress.h"
#include <core/session/run_control.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace caliper_live { class Attachment; }

namespace caliper_host {

struct RunSample {
    double value;
    std::optional<std::int64_t> step;
};

struct RunReadout {
    std::string state;   // a run's state, or caliper::kRunNotStarted
    std::string failure;   // why the run failed (RunFailure::app), with the state "failed"
    std::optional<std::int64_t> step;
    std::optional<RunSample> accuracy, loss;
    // The incoming demo has a different ID. An attached stream can also report "starting".
    bool awaiting_attachment = false;
};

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
    // A published page borrows the state for this draw. The enclosing desktop
    // scope still owns the demo readout and the project guide.
    LoadingRun(const std::optional<caliper_builder::RunState>& state, std::string page_state)
        : LoadingRun(nullptr, std::move(page_state)) {
        if (state) published_ = &*state;
    }
    LoadingRun(caliper_builder::RunControl* run, const caliper_live::Attachment& attachment,
               bool mnist_project, bool mnist_attachment, std::string_view demo_state = {}, std::string failure = {});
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

    // The page's own status in place of each loading card, as for a run that failed before it sent data.
    void show_instead(LoadSurface surface) { instead_ = std::move(surface); }
    static const LoadSurface* instead() { return current_ && current_->instead_ ? &*current_->instead_ : nullptr; }

    static const caliper_builder::RunState* snapshot() {
        if (!current_ || !current_->run_) return current_ ? current_->published_ : nullptr;
        auto* scope = desktop_frame();
        if (!scope || scope->run_ != current_->run_) scope = current_;
        if (!scope->state_) scope->state_ = scope->run_->state();
        return &*scope->state_;
    }

    static const RunReadout* readout() {
        const auto* frame = desktop_frame();
        return frame && frame->readout_ ? &*frame->readout_ : nullptr;
    }

    static bool mnist_project() {
        const auto* frame = desktop_frame();
        return frame && frame->mnist_project_;
    }

private:
    static LoadingRun* desktop_frame() {
        auto* frame = current_;
        while (frame && !frame->desktop_) frame = frame->previous_;
        return frame;
    }

    caliper_builder::RunControl* run_;
    const caliper_builder::RunState* published_ = nullptr;
    std::string page_state_;
    std::optional<LoadSurface> instead_;
    LoadingRun* previous_;
    std::optional<caliper_builder::RunState> state_;
    std::optional<RunReadout> readout_;
    bool desktop_ = false;
    bool mnist_project_ = false;
    inline static thread_local LoadingRun* current_ = nullptr;
};

}  // namespace caliper_host
