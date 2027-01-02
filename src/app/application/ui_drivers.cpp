// The frame thread supplies scripted input to the hidden app. CaliperApp
// owns both drivers and reports script errors on the standard error stream.
#include "app/application/application.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/open_work.h"
#include "app/shell/stderr_line.h"
#include "protocol/env_gen.h"
#include "runtime/live/live_ui_driver.h"
#include "runtime/ui/ui_log.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <backends/imgui_impl_glfw.h>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#if CALIPER_WITH_BUILDER
#include "core/blueprint/blueprint.h"
#include "core/session/event.h"
#include "core/session/session.h"
#include <optional>
#endif

namespace caliper_app {

using caliper_host::kUiLogPrefix;
using caliper_host::StderrLine;

void CaliperApp::start_ui_drivers() {
    // Testing aid: CALIPER_TEST_UI=<script> plays scripted mouse and key
    // input into the live page (live/live_ui_driver.h), only while the
    // window is hidden, so a test clicks the real widgets and nothing
    // appears on the screen.
    if (const char* ui = std::getenv(caliper_env::kTestUi)) {
        if (hidden_ && *ui) {
            ui_driver_ = std::make_unique<caliper_live::UiDriver>(ui);
            give_ui_driver_blueprint_hooks();
        }
        else if (*ui) StderrLine() << kUiLogPrefix << caliper_env::kTestUi << " needs --hidden; ignored";
    }
    // The same for the blueprint page (builder/blueprint_ui_driver.h), whose shots
    // go to CALIPER_TEST_BLUEPRINT_UI_SHOTS.
    if (const char* su = std::getenv(caliper_env::kTestBlueprintUi)) {
        const char* dir = std::getenv(caliper_env::kTestBlueprintUiShots);
        if (hidden_ && *su) blueprint_ui_ = std::make_unique<caliper_host::BlueprintUiDriver>(su, dir ? dir : ".");
        else if (*su) StderrLine() << kUiLogPrefix << caliper_env::kTestBlueprintUi << " needs --hidden; ignored";
    }
}

// The UI drivers' presses as the platform delivers them (CALIPER_TEST_UI's and
// CALIPER_TEST_BLUEPRINT_UI's `stale` drags): through ImGui's GLFW callback, which runs the app's
// window callback, with (x, y) as the pointer's place in the window, since a hidden window's
// real cursor is the person's and is not read here.
void CaliperApp::platform_button(int button, bool down, float x, float y) {
    press_at_valid_ = true;
    press_at_[0] = x;
    press_at_[1] = y;
    ImGui_ImplGlfw_MouseButtonCallback(window_, button, down ? GLFW_PRESS : GLFW_RELEASE, 0);
    press_at_valid_ = false;
}

const char* CaliperApp::page_name() const {
    return page_ == AppPage::Blueprint ? "blueprint" : page_ == AppPage::Landing ? "landing"
        : page_ == AppPage::Instrument ? "instrument" : "live";
}

// The open work of the app after a complete draw, for the `press` step of the two script drivers.
std::vector<caliper_ui::OpenWork> CaliperApp::open_work() const {
    caliper_host::AppWork app;
    app.page_change = pending_home_ || pending_live_home_ || pending_blueprint_home_ || pending_detach_ || next_workspace_;
    app.instrument_open = !pending_blueprint_open_.empty() || demo_open_inflight_ || !pending_demo_launch_id_.empty() ||
        new_requested_ || new_pending_ || !pending_drops_.empty();
    app.project_open = !pending_project_.empty();
    app.recent_projects = recent_updates_pending();
#if CALIPER_WITH_BUILDER
    // While a save question is open, only the person can end the demo preparation.
    app.project_open |= demo_preparation_.opening() && !save_prompt_.waiting();
    app.stream_open = (pending_stream_ && !pending_stream_->link.empty()) || !pending_mnist_session_.empty();
    app.run_start = page_run_.has_value();
    app.run_stop = caliper_builder::run_to_stop(demo_runs_cache_).stopping;
    app.settings_request = agent_settings_.busy();
    app.setup_action = agent_settings_.features_busy() || agent_settings_.demos_busy();
    app.demo_python = std::any_of(demo_python_.probes.begin(), demo_python_.probes.end(),
                                  [](const auto& probe) { return probe.second.busy(); });
#endif
    return caliper_host::open_work(*session_, jobs_tray_, page_ == AppPage::Blueprint ? blueprint_page_.get() : nullptr,
                                   &save_prompt_, app);
}

void CaliperApp::record_blueprint_ui() {
    blueprint_ui_->set_command_line(landing_.command_text());
    blueprint_ui_->set_cards(approvals_->shown_waiting());
    {
        const int sel = landing_.selected_index();
        blueprint_ui_->set_landing(landing_, sel >= 0 && sel < loader_->count() ? loader_->at(sel).manifest.id : std::string());
    }
    blueprint_ui_->set_save_prompt(&save_prompt_);
#if CALIPER_WITH_BUILDER
    blueprint_ui_->set_agent_settings(&agent_settings_);
#endif
    blueprint_ui_->set_open_work(open_work());
    blueprint_ui_->finish_draw(*blueprint_page_, *session_, jobs_tray_, chat_.get());
}

void CaliperApp::feed_blueprint_ui() {
    blueprint_ui_->set_drop([this](std::vector<std::string> paths) { on_drop(std::move(paths)); });
    blueprint_ui_->set_choose_folder([this](const std::string& folder) { return landing_.choose_folder(folder); });
    blueprint_ui_->set_platform_button([this](int b, bool down, float x, float y) { platform_button(b, down, x, y); });
    blueprint_ui_->set_browser_back([this] { take_back_from_browser(); });
    blueprint_ui_->set_close([this] { request_window_close(); });
    blueprint_ui_->feed(*blueprint_page_, chat_.get());
    if (blueprint_ui_->take_shot_request()) captures_.add(caliper_host::BlueprintUiDriver::kShotTicket, caliper_api::CaptureContent::window);
    for (const std::string& line : blueprint_ui_->take_log()) StderrLine() << kUiLogPrefix << line;
    if (blueprint_ui_->quit()) glfwSetWindowShouldClose(window_, GLFW_TRUE);
    if (blueprint_ui_->done() && blueprint_ui_->released()) {   // a last click is released first
        StderrLine() << kUiLogPrefix << (blueprint_ui_->error().empty() ? "done" : "stopped: " + blueprint_ui_->error());
        blueprint_ui_.reset();
    }
}

// CALIPER_TEST_UI's steps on the blueprint page (live_ui_driver.h): a scene
// panel of the open blueprint that draws its live scene, a pick or a drag in
// it, and a long poll of events.wait that waits on the event ring.
void CaliperApp::give_ui_driver_blueprint_hooks() {
#if CALIPER_WITH_BUILDER
    caliper_live::UiDriver::BlueprintHooks h;
    h.scene_ready = [this](const std::string& id) { return scene_panel_ready(id); };
    h.scene_pick = [this](const std::string& id, float u, float v) {
        return blueprint_page_->pick_scene(id, u, v);
    };
    h.scene_probe = [this](const std::string& id, float rect[4], std::string* probe) {
        caliper_host::BlueprintPage::ScenePanelProbe p;
        if (!scene_panel_ready(id) || !blueprint_page_->scene_probe(id, &p)) return false;
        for (int i = 0; i < 4; ++i) rect[i] = p.rect[i];
        *probe = "scene " + std::to_string(p.scene_frames) + " programs " + std::to_string(p.program_frames) +
                 " step " + std::to_string(p.step) + " down " + (p.down ? "1" : "0") + " pick " +
                 (p.pick_pending ? "1" : "0") + " camera " + p.camera + " drawn " + p.drawn;
        return true;
    };
    h.platform_button = [this](int b, bool down, float x, float y) { platform_button(b, down, x, y); };
    h.long_poll_held = [this](const std::string& kind) -> std::optional<bool> {
        const std::optional<caliper_builder::EventKind> k = caliper_builder::event_kind_from_name(kind);
        if (!k && !kind.empty()) return std::nullopt;
        caliper_builder::Session* s = session_->session();
        return s && s->events().waiting(k) > 0;
    };
    ui_driver_->set_blueprint_hooks(std::move(h));
#endif
}

#if CALIPER_WITH_BUILDER
bool CaliperApp::scene_panel_ready(const std::string& id) {
    namespace blueprint = caliper_builder::blueprint;
    caliper_builder::Session* s = session_->session();
    CaliperCore* core = live_.core();
    if (page_ != AppPage::Blueprint || !s || !core) return false;
    const std::optional<caliper_builder::OpenBlueprint> open = s->open_blueprint();
    const blueprint::Panel* p = open ? open->blueprint.find_panel(id) : nullptr;
    if (!p || p->primitive != blueprint::Primitive::scene) return false;
    // A panel of entities draws its own scene, and another one the live scene that it binds.
    return blueprint_page_->scene_ready(id);
}
#endif

void CaliperApp::feed_ui_driver() {
    ui_driver_->feed();
    for (const std::string& line : ui_driver_->take_log()) StderrLine() << kUiLogPrefix << line;
    if (ui_driver_->done()) {
        StderrLine() << kUiLogPrefix << (ui_driver_->error().empty() ? "done" : "stopped");
        ui_driver_.reset();
    }
}

} // namespace caliper_app
