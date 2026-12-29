// The frame thread owns the desktop state and handles startup failures.
// Field order fixes construction and reverse destruction order.
#pragma once

#include "app/api/api_server.h"
#include "app/api/app_api.h"
#include "app/api/command_gateway.h"
#include "app/api/window_captures.h"
#include "app/application/window_input.h"
#include "app/application/workspace_change.h"
#include "app/builder/app_providers.h"
#include "app/builder/app_session.h"
#include "app/builder/approval_cards.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/builder/chat_pane.h"
#include "app/builder/save_prompt.h"
#include "app/builder/workspace_events.h"
#include "app/pages/instrument_page.h"
#include "app/pages/landing_screen.h"
#include "app/pages/recent_workspaces.h"
#include "app/platform/desktop_menu.h"
#include "app/platform/folder_picker.h"
#include "app/shell/desktop_settings.h"
#include "app/shell/frame_log.h"
#include "app/shell/stop_request.h"
#include "app/shell/stream_attach.h"
#include "cli/cli.h"
#include "core/jobs/job_system.h"
#include "protocol/base/app_paths.h"
#include "runtime/instrument_host/instrument_loader.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/instrument_host/negotiation.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_ui_driver.h"
#include "runtime/loading/step_rate.h"
#include "runtime/renderer/host_renderer.h"
#include <GLFW/glfw3.h>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#if CALIPER_WITH_BUILDER
#include "app/application/demo_feature_probe.h"
#include "app/builder/agent_settings.h"
#include "app/builder/demo_open.h"
#include "app/shell/demo_workspace.h"
#include "core/blueprint/blueprint.h"
#include "core/runner/model_runner.h"
#include "core/session/runner_commands.h"
#include "core/session/session.h"
#include "runtime/live/live_programs.h"
#include <optional>
#include <set>
#endif

namespace caliper_host { class PageCapture; }

namespace caliper_app {

// An empty detail gives the product name. The caller owns the title.
std::string app_window_title(const std::string& detail = {});

using caliper_builder::AppPage;

class CaliperApp {
public:
    // `instrument_dirs`: the --instruments folders, searched first. `hidden`:
    // the window is never shown (--hidden, CALIPER_HIDDEN=1), a testing aid.
    explicit CaliperApp(std::vector<std::string> instrument_dirs, bool hidden = false);

    void choose_launch_workspace(const caliper_host::CommandLine& cl);
    bool initialize();
    void start_session(const caliper_host::CommandLine& cl);
    void start_api(const caliper_host::CommandLine& cl, caliper_host::AppApi::StartedBy by);
    void attach_at_start(const std::string& link);
    void run(const caliper_host::StopRequest& stop);
    void cleanup();

private:
    struct FrameTrace;
#if CALIPER_WITH_BUILDER
    std::string pen_frame(const FrameTrace& trace, const caliper_builder::PageFrame* page,
                          int width, int height, std::int64_t submit_ns);
#endif
    void start_frame_log();
    void log_frame(FrameTrace& trace);

    void set_workspace(std::string dir);
    void reopen_at_launch();
    void configure_workspace_session(caliper_host::AppSession::Options so);

    // Who uses a Caliper API that the app started without --api: the side
    // chat's agent, or Open in browser.
    enum class ApiUser { chat, browser };
    bool api_for(ApiUser user, std::string* started);
    bool start_api_here(ApiUser user, std::string* started);
    std::string open_in_browser(const std::string& instrument);
    void take_back_from_browser();

    bool create_window_and_init(int ww, int wh);
    bool desktop_menu_enabled(caliper_host::DesktopMenu::Action action);
    void request_window_close();
    void on_close_request();

    void sync_alive_host();
    void show_alive_host();
    void note_failed_jobs(const std::vector<caliper_host::JobSystem::JobView>& views);
    void start_ui_drivers();
    void platform_button(int button, bool down, float x, float y);
    void record_blueprint_ui();
    std::vector<caliper_ui::OpenWork> open_work() const;
    const char* page_name() const;
    void feed_blueprint_ui();
    void give_ui_driver_blueprint_hooks();
#if CALIPER_WITH_BUILDER
    bool scene_panel_ready(const std::string& id);
#endif
    void feed_ui_driver();

    void request_project(const std::string& folder, const char* from);
    void open_project_now(const std::string& folder, const std::string& from);
    std::string project_name() const;
    void show_project_workspace();
    void show_open_workspace();
    void resume_project_instrument();
    void open_first_instrument();
    void after_workspace_close(WorkspaceChange::Target target, std::function<void()> open);
    void switch_workspace(const std::string& new_workspace, const std::string& from);
    std::string workspace_relative(const std::string& path) const;
    static std::string home_relative(const std::string& path);
    static bool demo_workspace(const std::string& dir);
    void remember_project(const std::string& dir);
    struct RecentUpdate {
        std::string folder;
        int64_t opened = 0;
        bool remove = false;
    };
    struct RecentUpdates {
        explicit RecentUpdates(const caliper_host::RecentProjects& value);
        ~RecentUpdates();
        void run();

        std::mutex mutex;
        std::condition_variable wake;
        caliper_host::RecentProjects projects;
        std::deque<RecentUpdate> pending;
        std::deque<std::pair<caliper_host::RecentProjects, std::string>> completed;
        bool ready = true;
        bool stopping = false;
        std::thread worker;
    };
    void queue_recent_update(const std::string& folder, int64_t opened, bool remove);
    void poll_recent_updates();
    bool recent_updates_pending() const;

    void scan_instruments();
    std::string workspace_instrument_id(const caliper_host::InstrumentEntry& a) const;
    void note_blueprint_instruments();
    void refresh_workspace_instruments();
    std::string listed_instruments_json();
    int workspace_blueprint_entry(const std::string& id) const;
    void log_scan(const std::string& dir, int added);
    void launch_from_landing(int idx);
    std::optional<std::string> started_library(const std::string& id);
    caliper_host::LaunchOutcome launch_by_id(const std::string& id, const caliper_api::CommandSource& source);
    void launch_instrument(int idx);
    void restart_instrument(int idx);
    void enter_instrument(int idx);
    void request_new_instrument();
    bool launch_blueprint_instrument(int idx, std::string* why, const caliper_api::CommandSource& source = {"ui"});
    void request_blueprint_open(const std::string& id, const caliper_api::CommandSource& source);
    void note_blueprint_open_answers();
    void new_blueprint(const std::string& title);
    void on_drop(std::vector<std::string> paths);
    void note_drops();
    void show_current_blueprint();
    void open_blueprint_page();
    void mark_blueprint_entry(int idx);
    void note_agent_blueprint();
    bool agent_settings_open() const;
    bool blueprint_escape_pressed() const;
    bool end_jobs(int idx);
    bool leave_instrument_page();
    void launch_after_home(std::string id, caliper_api::CommandSource source);
    void leave_blueprint_page();

#if CALIPER_WITH_BUILDER
    void refresh_external_demos();
    const caliper_host::BuiltInDemo* find_builtin_demo(const std::string& id) const;
    bool python_uses_managed(const std::string& python_exe) const;
    void refresh_demo_python_state();
    std::vector<LandingScreen::DemoEntry> build_landing_demos() const;
    void request_install_feature(const std::string& feature_id);
    std::string demo_for_instrument(const caliper_host::InstrumentEntry& entry) const;
    void request_launch_demo(const std::string& demo_id, const std::string& instrument = {}, bool mnist_script = false);
    bool can_open_live_mnist();
    void launch_builtin_demo_now(const std::string& demo_id, const std::string& instrument = {},
                                 const std::string& stream = {}, bool mnist_script = false);
    void finish_demo_preparation();
    void open_demo_tab(const std::string& instrument, const std::string& stream, bool mnist_script);
#else
    void launch_builtin_demo_now(const std::string&, const std::string&, const std::string&, bool);
#endif

    void detach_live();
    struct Previous;
    bool make_room_for(const std::string& session, Previous* previous, bool keep_page = false);
    void restore_previous(const Previous& p);
    void attach_refused();
    void begin_stream(const std::string& link, const std::string& managed, bool cancels,
                      caliper_live::Attachment::StreamReady ready);
    void attach_session(const std::string& token);
    void attach_session_now(const std::string& token);
    void attach_stream(const std::string& link);
    void attach_stream(caliper_host::StreamAttachRequest request);
    void start_stream_request(caliper_host::StreamAttachRequest request);
    void attach_stream_now(caliper_host::StreamAttachRequest request);
    void autoattach();
    void show_live_page();
    void leave_live_page();
    void set_live_title();
    void wait_for_frame_tick();
    void draw_live_page(caliper_host::PageCapture* capture);
    std::string live_display_text(const std::string& text, const std::string& fallback) const;
    void note_control_lines();
    void tap_live_events();
    void note_live_events();
#if CALIPER_WITH_BUILDER
    void frame_runner();
    void close_runner();
#endif

    void serve_api();
    void api_audio(const caliper_api::Call& c);
    void capture_error(uint64_t t, int status, const std::string& why);
    std::string api_address() const;

    std::vector<std::string> instrument_dirs_;  // --instruments, in order
    bool hidden_ = false;                       // --hidden: the window is never shown
    caliper_host::DesktopSettings desktop_settings_;
#if !CALIPER_WITH_BUILDER
    std::string desktop_settings_note_;
#endif
    WindowPointer pointer_;
    GLFWwindow* window_ = nullptr;
    std::unique_ptr<caliper_host::HostRenderer> renderer_;
    AppPage page_ = AppPage::Landing;
    LandingScreen landing_;
    std::unique_ptr<caliper_host::InstrumentLoader> loader_ =
        std::make_unique<caliper_host::InstrumentLoader>(caliper_host::host_caps(),
                                                         caliper::app_data_path("data"),
                                                         &caliper_host::host_job_system());
    int active_instrument_ = -1;
    bool pending_home_ = false;
    std::function<void()> after_home_;  // An open that needs the previous callbacks to return.
    double last_frame_time_ = 0.0;
    caliper_host::WorkspaceEvents workspace_events_;
    caliper_host::JobsTray jobs_tray_;      // every page; failures kept until cleared
    caliper_host::InstrumentPage page_view_;  // the instrument page: bars, dock space, instrument
    bool popup_open_prev_ = false;    // a popup was open at the end of last frame
    // F4 Attach to process: the live sessions the landing lists, the one
    // attached session (hosted core) and what Activity names it by.
    caliper_live::SessionList sessions_;
    caliper_live::Attachment live_;
    caliper_host::StepRate step_rate_;   // of the attached run
    caliper_live::AttachmentRunLink run_link_{live_};   // the session's run control acts through it
    std::string live_script_;
    int32_t live_pid_ = 0;
    std::shared_ptr<const Previous> live_previous_;   // while the script has not answered the attach
    bool pending_live_home_ = false;  // Home from the live page: the landing after render
    bool pending_detach_ = false;     // Detach on the live page: detach after render
    std::string live_url_;            // the attached stream's link (attach_stream), "" otherwise
    std::unique_ptr<caliper_host::BlueprintPage> blueprint_page_ =
        std::make_unique<caliper_host::BlueprintPage>();  // the session's open blueprint (instrument.open)
    caliper_host::AppProviders providers_;  // live views, feed channels and metrics as catalog sources
    std::unique_ptr<caliper_host::ApprovalTray> approvals_ =
        std::make_unique<caliper_host::ApprovalTray>();  // the agents' requests that wait for the person
    caliper_host::SavePrompt save_prompt_;  // "Save changes to <name>?" before the person's replacement or quit
    bool quit_confirmed_ = false;           // the person answered the close's question
    std::unique_ptr<caliper_host::ChatPane> chat_ =
        std::make_unique<caliper_host::ChatPane>();      // the side chat, on the blueprint and live pages
#if CALIPER_WITH_BUILDER
    std::unique_ptr<caliper_runner::ModelRunner> runner_;   // the managed runs (design/hosted-runs.md)
    caliper_builder::Session* runner_session_ = nullptr;    // the session that holds its run sources
    caliper_host::AgentSettings agent_settings_;   // the widget agent's settings, a popup over any page
    caliper_live::AppProgramHost program_host_;    // the open blueprint's programs in the attached script
    caliper_live::AttachmentProgramLink program_link_{live_};
    std::vector<caliper_host::BuiltInDemo> external_demos_;
    caliper_host::DemoPreparation demo_preparation_;
    std::optional<caliper_host::BuiltInDemo> active_demo_;
    caliper_builder::blueprint::Blueprint demo_capture_;
    std::set<std::string> demo_forks_attempted_;
    std::future<caliper_builder::CommandResult> demo_run_request_;   // the start that the command queue holds
    std::string demo_launch_run_id_;
    std::optional<std::string> demo_launch_without_child_;
    bool pending_mnist_script_run_ = false;
    // The run that a press of the page bar's run control or a command started, until it is attached or ends. The windows
    // wait for this exact run. An empty ID means the press has not reached the runner.
    std::optional<std::string> page_run_;
    std::string newest_run_;   // the last run of the runner that the windows know of
    // Why that run did not start or failed before it was attached, until the next start or attachment. Empty texts
    // mean that its script ended with no error.
    std::optional<caliper_builder::RunFailure> page_run_failure_;
    std::vector<caliper_builder::RunEntry> demo_runs_cache_;
    std::string live_managed_run_;   // existing runner ID for the current attachment
    std::string home_instrument_title_;   // last instrument shown in this workspace
    mutable caliper_host::DemoScriptCheck demo_script_check_;
    double demo_refresh_at_ = 0;
    std::vector<caliper_host::BuiltInDemo> builtin_demos_;  // discovered from shipped_examples_dir()
    DemoPythonState demo_python_;
#endif
    std::string pending_demo_instrument_;
    std::string pending_demo_launch_id_;                    // built-in demo id to launch after save prompt
    bool pending_mnist_script_launch_ = false;
    // The start screen's recent projects (pages/recent_projects.h), in
    // recent-projects.json in the app-data folder, and a folder that Open
    // Project or New Project opens as the workspace once the save prompt has
    // answered, with what opened it ("Open Project", "New Project").
    caliper_host::RecentProjects recent_projects_;
    std::unique_ptr<RecentUpdates> recent_updates_;
    caliper_host::FolderChooser folder_chooser_;   // the start screen's folder chooser (folder_picker.h)
    caliper_host::LaunchChoice launch_;            // the workspace at launch (choose_launch_workspace)
    std::string recorded_project_;      // the workspace last put on the list (or found to be a demo's)
#if CALIPER_WITH_BUILDER
    std::optional<caliper_host::StreamAttachRequest> pending_stream_;
    std::string pending_mnist_session_;
    bool stream_demo_ = false;  // the external trainer owns the run until detach
#endif
    std::string pending_project_;
    std::string pending_project_from_;
    WorkspaceChange next_workspace_;
    bool demo_open_inflight_ = false;                       // demo instrument.open is queued or awaiting take_open()
    caliper_host::CommandLine cl_;          // for starting Caliper API later, for the chat
    bool api_started_here_ = false;         // the app started the API without --api (api_for())
    bool api_for_chat_ = false;             // ... and the side chat's agent uses it
    bool api_for_browser_ = false;          // ... and Open in browser gave its link out
    // The instrument an agent opened while a library instrument's page showed,
    // which that page's status bar names (note_agent_blueprint()); "" for none.
    std::string agent_blueprint_note_;

    bool pending_blueprint_home_ = false;  // Home on the blueprint page: leave after render
    std::string workspace_dir_;       // the session's workspace, whose blueprint-based instruments are listed
    std::string pending_blueprint_open_;   // a workspace blueprint-based instrument to open once the session is open
    caliper_api::CommandSource pending_blueprint_source_{"ui"};
    bool pending_mnist_script_open_ = false;   // the queued instrument.open belongs to the hidden script's initial launch
    bool mnist_script_open_inflight_ = false;  // ownership of the submitted instrument.open until its answer
    std::vector<std::vector<std::string>> pending_drops_;   // files dropped on the window, in order
    bool new_requested_ = false;      // a new blueprint waits for the session
    bool new_pending_ = false;        // its blueprint.new is in the queue
    bool drop_new_asked_ = false;     // the first pending drop asked for a new blueprint
    std::string drop_new_error_;      // why that blueprint.new failed, for the drop's refusal
    std::string pending_new_title_;
    std::string blueprint_entry_;          // the manifest id of the blueprint-based instrument the page shows, or ""
    uint64_t instruments_saved_ = 0;  // AppSession::instruments_saved() when last listed
    caliper_host::AppApi api_;        // Caliper API (--api); not running without it
    caliper_host::WindowCaptures captures_;   // the API's and the session's captures of the window's frame
    std::unique_ptr<caliper_host::AppSession> session_ =
        std::make_unique<caliper_host::AppSession>();       // the builder session of the workspace
    double frame_tick_t_ = 0.0;       // start of the current frame that waited for the 60 Hz tick
    bool press_at_valid_ = false;     // a UI driver's press gives the pointer's place (platform_button())
    double press_at_[2] = {0.0, 0.0};
    // The log stays open through teardown. The frame loop owns its samples.
    caliper_host::FrameLog frame_log_;
    std::filesystem::path pen_dir_;
    int autoattach_pid_ = 0;          // CALIPER_AUTOATTACH, until attached
    std::unique_ptr<caliper_live::UiDriver> ui_driver_;   // CALIPER_TEST_UI with --hidden
    std::unique_ptr<caliper_host::BlueprintUiDriver> blueprint_ui_;   // CALIPER_TEST_BLUEPRINT_UI with --hidden
    bool chromeless_ = false;         // CALIPER_CHROMELESS=1: instrument page without bars
};

} // namespace caliper_app
