#if CALIPER_WITH_BUILDER
// Native project loads read the run attachment and saved durations.
// The app and Caliper Web share the draw code in project_loading_surfaces.cpp.
#include "runtime/loading/workspace_loading.h"
#include "runtime/loading/loading_run.h"
#include "protocol/base/app_paths.h"
#include "core/workspace/workspace_files.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_views_state.h"
#include <core/blueprint/blueprint.h>
#include <core/commands/sha256.h>
#include <algorithm>
#include <cmath>
#include <utility>

namespace caliper_host {
namespace cb = caliper_builder;
namespace {

struct DemoGuide {
    std::string_view id;
    InstrumentGuide guide;
};

constexpr DemoGuide mnist_guides[] = {
    {"class_separation", {"Class Separation", "How well does the model separate the digit classes?",
        "Select a point to inspect a test digit. Drag a class axis to change the view."}},
    {"decision_boundary", {"Decision Boundary", "Where does the prediction change as one digit blends into another?",
        "Select two digits. Move the blend slider to see where the predicted class changes."}},
    {"digit_occlusion", {"Digit Occlusion", "Which part of the digit does the model need to recognize it?",
        "Drag the cover across a digit or select a cell on the map. Watch how the score changes."}},
    {"spatial_robustness", {"Spatial Robustness", "Which shifts and rotations change the prediction?",
        "Select a test digit. Change its position or angle to see how the prediction responds."}},
    {"stroke_evidence", {"Stroke Evidence", "How does each layer of the model respond to a digit?",
        "Draw a digit in Digit Canvas or select a stamp. Select a layer to inspect its response."}},
};

LoadProgress::Durations last_durations(const std::filesystem::path& file) {
    LoadProgress::Durations result{};
    if (file.empty()) return result;
    std::string text;
    if (caliper_workspace::read_regular(caliper::app_data_dir(), file, cb::blueprint::limits::kTextBytes, text))
        return result;
    const auto values = nlohmann::json::parse(text, nullptr, false);
    if (!values.is_object()) return result;
    for (size_t i = 0; i < result.size(); ++i) {
        const auto value = values.find(caliper::load_stage_keys[i]);
        if (value == values.end()) continue;
        if (!value->is_number()) return {};
        result[i] = value->get<double>();
        if (!std::isfinite(result[i]) || result[i] < 0) return {};
    }
    if (!std::isfinite(std::accumulate(result.begin(), result.end(), 0.0))) return {};
    return result;
}

// The step of the attached run: the step of the last control report, raised to the newest step of the live views.
// A running script sends this report at most one time each second (RUN_REPORT_S in _controls.py), and its views bring
// newer steps between two reports. A script can also count a step before its views arrive, or without a view.
std::optional<std::int64_t> attached_step(const cb::RunState* run, const caliper_live::Attachment& attachment) {
    const auto newest = newest_view_step(attachment);
    if (!run || !run->step || *run->step < 0) return newest;
    return std::max(newest.value_or(0), *run->step);
}

}  // namespace

std::optional<std::int64_t> newest_view_step(const caliper_live::Attachment& attachment) {
    std::int64_t newest = -1;
    if (const auto* core = attachment.core(); core && core->live_views)
        for (const auto& view : core->live_views->views)
            if (view) newest = std::max(newest, view->step);   // INT64_MIN for a view without a step
    return newest >= 0 ? std::optional(newest) : std::nullopt;
}

const InstrumentGuide* mnist_instrument_guide(std::string_view id) {
    for (const auto& item : mnist_guides)
        if (item.id == id) return &item.guide;
    return nullptr;
}

LoadingRun::LoadingRun(cb::RunControl* run, const caliper_live::Attachment& attachment,
                       bool mnist_project, bool mnist_attachment, std::string_view demo_state, std::string failure,
                       StepRate* rate)
    : LoadingRun(run) {
    frame_ = true;
    mnist_project_ = mnist_project;
    const auto* core = attachment.core();
    const auto& status = attachment.status();
    if (attachment.attached()) step_ = attached_step(snapshot(), attachment);
    if (rate) {
        const auto* live = attachment.attached() && status.alive && !status.pending ? snapshot() : nullptr;
        rate_ = rate->update(live && (live->state == "running" || live->state == "stepping"), step_, StepRate::Clock::now());
    }
    if (!demo_state.empty()) {
        auto& incoming = readout_.emplace();
        incoming.state = demo_state;
        incoming.awaiting_attachment = demo_state == "starting";
        failure_ = std::move(failure);
        return;
    }
    if (!attachment.attached()) return;

    auto& readout = readout_.emplace();
    if (const auto* state = snapshot()) readout.state = state->state;
    readout.step = step_;
    readout.rate = rate_;
    if (status.pending) readout.state = "starting";
    else if (!status.alive && readout.state != "finished") {
        // A stream only ends. The runner's list says whether its script failed.
        readout.state = failure.empty() ? "exited" : "failed";
        failure_ = std::move(failure);
    }
    else if (readout.state.empty() || readout.state == "none") readout.state = "connected";

    if (!mnist_attachment || !core || !core->live_views) return;
    for (const auto& view : core->live_views->views) {
        if (!view || view->kind != CALIPER_LIVE_KIND_SERIES || view->values.empty()) continue;
        auto* sample = view->name == "accuracy" ? &readout.accuracy : view->name == "loss" ? &readout.loss : nullptr;
        if (!sample || !std::isfinite(view->values.back())) continue;
        // The applied display value and its stamp describe the same series tail.
        sample->emplace(RunSample{view->values.back(), {}});
        if (view->step >= 0) (*sample)->step = view->step;
    }
}

void ProjectLoading::select(const std::string& workspace, const std::string& instrument) {
    progress_.reset();
    wait_step_.reset();
    record_selection_ = true;
    real_load_ = false;
    scan_pending_ = false;
    file_ = instrument.empty() ? std::filesystem::path{} : std::filesystem::path("load-durations") /
            (cb::command_sha256_hex(workspace + '\0' + instrument) + ".json");
    previous_durations_ = last_durations(file_);
}

void ProjectLoading::finish(bool complete) {
    const auto durations = end(complete);
    if (!durations) return;
    nlohmann::json values = nlohmann::json::object();
    for (size_t i = 0; i < durations->size(); ++i)
        if ((*durations)[i] > 0) values[caliper::load_stage_keys[i]] = (*durations)[i];
    caliper_workspace::write_regular(caliper::app_data_dir(), file_, values.dump());
}

bool ProjectLoading::replacing_run(const cb::RunReadout* run) const {
    if (!run || !run->awaiting_attachment) return false;
    // A detach can leave retained panels. A first launch with no prior run keeps its normal load stages.
    if (had_attachment_) return true;
    const auto* live = LoadingRun::snapshot();
    return live && live->attached;
}

}  // namespace caliper_host
#endif
