// Start a demo after the save decision.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include <string>
#if CALIPER_WITH_BUILDER
#include "app/builder/demo_open.h"
#include "app/pages/landing_screen.h"
#include "app/pages/workspace_restore.h"
#include "app/shell/demo_workspace.h"
#include "app/shell/stream_attach.h"
#include "core/blueprint/blueprint.h"
#include "protocol/base/app_paths.h"
#include <filesystem>
#include <iostream>
#include <system_error>
#include <utility>
#endif
#if defined(__APPLE__) && CALIPER_WITH_BUILDER
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_net_source.h"
#include "runtime/live/live_views_state.h"
#endif

#if CALIPER_WITH_BUILDER
void CaliperApp::request_launch_demo(const std::string& demo_id, const std::string& instrument, bool by_person,
                                     bool mnist_script) {
    const auto* demo = find_builtin_demo(demo_id);
    if (!demo) return;
    for (const auto& item : build_landing_demos()) {
        if (item.demo.id != demo_id) continue;
        if (!item.demo.launchable || !item.missing_features.empty()) {
            landing_.log("demo", demo->title, item.demo.launch_note.empty()
                ? LandingScreen::demo_missing_feature_message(demo->title, item.missing_features) : item.demo.launch_note);
            return;
        }
        if (item.checking || !item.installing_feature.empty() || item.demo.status == "Installing") return;
    }
    mnist_script = mnist_script && demo->id == "mnist" && demo->demo_dir.empty();
    caliper_host::request_demo_workspace(save_prompt_, workspace_dir_, *demo, [this, demo_id, instrument, by_person, mnist_script] {
        demo_without_run_ = false;
        demo_launch_by_person_ = by_person;
        pending_demo_launch_id_ = demo_id;
        pending_demo_instrument_ = instrument;
        pending_mnist_script_launch_ = mnist_script;
    });
}

#ifdef __APPLE__
bool CaliperApp::can_open_live_mnist() {
    const auto& st = live_.status();
    if (live_url_.empty() || !st.alive || st.pending || st.session.empty() ||
        !live_.attached() || !runner_) return false;
    const auto* demo = find_builtin_demo("mnist");
    if (!demo || !demo->demo_dir.empty()) return false;
    auto* core = live_.core();
    auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(core));
    return net && net->programs_ready(nullptr) && net->supports_interpretation() &&
           caliper_live_views::find(core, "probe.class_separation.images") &&
           caliper_live_views::find(core, "probe.class_separation.labels") &&
           caliper_live_views::find(core, "probe.class_separation.logits") &&
           runner_->run_for_stream(live_url_).empty();
}
#endif

void CaliperApp::launch_builtin_demo_now(const std::string& demo_id, const std::string& instrument,
                                         const std::string& stream, bool mnist_script) {
    const auto* found = find_builtin_demo(demo_id);
    if (!found) return;
    caliper_host::BuiltInDemo demo = *found;
    const bool local_run_requested = stream.empty() && demo_launch_by_person_ &&
        demo.demo_dir.empty() && !demo.run_script.empty();
    const auto target = std::filesystem::path(caliper::demo_workspaces_root()) / demo.id / "workspace";
    std::error_code ec;
    const bool same = active_demo_ && active_demo_->id == demo.id &&
                      std::filesystem::equivalent(workspace_dir_, target, ec) && !ec;
    if (!same) {
        std::string workspace, error;
        const auto preparation_failed = [&] {
            landing_.log("demo failed", demo.title, error);
            if (local_run_requested) demo_launch_without_child_ = error;
            if (mnist_script && blueprint_ui_) blueprint_ui_->mnist_launch_refused();
        };
        auto skipped = [&](const std::string& path) { landing_.log("demo update skipped", demo.title, path); };
        auto noted = [&](const std::string& event, const std::string& detail) {
            std::cerr << "[demo] " << event << ": " << detail << std::endl;
            landing_.log(event, demo.title, detail);
        };
        if (!caliper_host::materialize_demo_workspace(demo, caliper::demo_workspaces_root(), &workspace, &error,
                                                      skipped, noted)) {
            preparation_failed();
            return;
        }
        caliper_builder::blueprint::Blueprint capture;
        if (!caliper_host::prepare_demo_launch(demo, workspace, &capture, &error)) {
            preparation_failed();
            return;
        }
        active_demo_ = std::move(demo);
        demo_capture_ = std::move(capture);
        demo_forks_attempted_.clear();
        demo_runs_cache_.clear();
        switch_workspace(workspace, "demo");
        program_host_.set_capture_blueprint(demo_capture_);
        if (!stream.empty()) {
            // switch_workspace detached the old core. The new workspace must own
            // retention before the first subscription, including for late joins.
            pending_stream_ = caliper_host::StreamAttachRequest{stream, caliper_host::StreamAttachIntent::Demo};
        }
    } else {
        session_->ensure_open();
    }
    if (!stream.empty()) {
        stream_demo_ = true;
        demo_launch_by_person_ = false;
    }
    caliper_host::remember_demo_workspace(active_demo_->id);
    // An instrument that this update deleted is gone from the workspace: the demo opens its default instrument.
    const bool requested_present = instrument.empty() || std::filesystem::is_directory(target / "instruments" / instrument, ec);
    caliper_host::open_demo_document(save_prompt_, *active_demo_, requested_present ? instrument : std::string(),
        {pending_blueprint_open_, pending_blueprint_source_, pending_mnist_script_open_, demo_open_inflight_,
         pending_demo_run_, pending_mnist_script_run_, mnist_script},
        [this] { open_blueprint_page(); return blueprint_page_->instrument_id(); });
    landing_.log("demo", active_demo_->title, home_relative(workspace_dir_));
}
#else
void CaliperApp::launch_builtin_demo_now(const std::string&, const std::string&, const std::string&, bool) {}
#endif
