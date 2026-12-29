// The frame thread owns the workspace session and reports open failures.
// The recent workspace worker returns results through a locked queue.
#include "app/application/application.h"
#include "app/api/command_gateway.h"
#include "app/api/window_captures.h"
#include "app/builder/app_hooks.h"
#include "app/builder/app_session.h"
#include "app/builder/approval_cards.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/chat_pane.h"
#include "app/builder/save_prompt.h"
#include "app/pages/landing_screen.h"
#include "app/pages/recent_workspaces.h"
#include "app/pages/workspace_restore.h"
#include "app/shell/stderr_line.h"
#include "cli/cli.h"
#include "core/error.h"
#include "core/jobs/job_system.h"
#include "core/names_gen.h"
#include "protocol/base/app_paths.h"
#include "protocol/caliper_codes.gen.h"
#include "protocol/env_gen.h"
#include "protocol/platform/process.h"
#include "runtime/instrument_host/host_services.h"
#include <GLFW/glfw3.h>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#if CALIPER_WITH_BUILDER
#include "app/builder/agent_settings.h"
#include "app/builder/inline_chat_app.h"
#include "app/shell/demo_workspace.h"
#include "cli/cli_setup.h"
#include "core/blueprint/blueprint.h"
#include "core/commands/permissions.h"
#include "core/runner/model_runner.h"
#include "core/session/piece_commands.h"
#include "core/session/piece_library.h"
#include "core/session/session.h"
#include "core/session/frame_snapshot.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include <optional>
#endif

namespace caliper_app {

// The builder session's workspace (app_session_options()), whose
// instruments/ folder the loader searches for blueprint-based instruments.
// Before initialize(); reading it creates nothing.
void CaliperApp::set_workspace(std::string dir) { workspace_dir_ = std::move(dir); }

// The workspace at launch (launch_choice, recent_workspaces.h): the last
// workspace, a project or a demo, reopens, as JetBrains reopens the last
// project on startup; a workspace that the command line names, a live link
// to attach (--url) and CALIPER_AUTOLAUNCH keep the start screen, as before.
void CaliperApp::choose_launch_workspace(const caliper_host::CommandLine& cl) {
    recent_projects_ = caliper_host::RecentProjects(caliper::app_data_path("recent-projects.json"));
    if (std::string why; !recent_projects_.load(&why)) landing_.log("recent projects not read", "recent-projects.json", why);
    const caliper_host::AppSession::Options options = caliper_host::app_session_options(cl);
    const char* autolaunch = std::getenv(caliper_env::kAutolaunch);
    const bool named = options.chosen || cl.command != caliper_host::CommandLine::Command::Run || !cl.url.empty() ||
                       (autolaunch && *autolaunch);
    if (named) {
        workspace_dir_ = caliper_host::landing_workspace(cl);
        return;
    }
    launch_ = caliper_host::launch_choice(false, {}, options.workspace, recent_projects_.projects(),
                                          caliper_host::last_demo(caliper::demo_workspaces_root()),
                                          caliper::demo_workspaces_root());
    workspace_dir_ = launch_.workspace;
}

// After the session started: the reopened workspace shows, a demo's
// without starting a run (a run starts only with the run control of its page);
// a newest project whose folder is gone leaves the start screen with its
// row selected and NOT FOUND, and says so in the Event Log.
void CaliperApp::reopen_at_launch() {
    if (!launch_.missing.empty()) {
        landing_.select_project(launch_.missing);
        landing_.log("project not opened", home_relative(launch_.missing), "the folder is not there");
    }
    if (!launch_.reopen) return;
#if CALIPER_WITH_BUILDER
    if (!launch_.demo.empty()) {
        pending_demo_launch_id_ = launch_.demo;
        return;
    }
#endif
    show_project_workspace();
}

// The builder session (builder/app_session.h) for the workspace of
// the command line. It opens nothing yet.
void CaliperApp::start_session(const caliper_host::CommandLine& cl) {
    cl_ = cl;
    save_prompt_.set_log([this](const std::string& e, const std::string& o, const std::string& d) { landing_.log(e, o, d); });
    std::string refused;   // a command script, which only a hidden app runs
    caliper_host::AppSession::Options so = caliper_host::app_session_options(cl, hidden_, &refused);
    so.workspace = workspace_dir_;
    if (!refused.empty()) {
        caliper_host::StderrLine() << "[session] " << refused;
        landing_.log("command script refused", caliper_env::kCommandScript, "needs --hidden");
    }
    // Every page's status bar shows the API's address while it runs.
    set_host_status_note([this] {
        std::string note = api_.running() ? "api " + api_address() : std::string();
        if (page_ == AppPage::Instrument && !agent_blueprint_note_.empty())
            note += (note.empty() ? "" : "  \xc2\xb7  ") + ("instrument " + agent_blueprint_note_ + " open");
        return note;
    });
#if !CALIPER_WITH_BUILDER
    set_host_status_flag([this] {
        return page_ == AppPage::Landing ? desktop_settings_.note() : std::string();
    });
#endif
    jobs_tray_.set_next_strip([this] { approvals_->draw_strip(); });
#if CALIPER_WITH_BUILDER
    jobs_tray_.cancel_command = [this](std::uint64_t id) {
        if (auto* s = session_->session()) {
            caliper_builder::CommandInvocation stop;
            stop.name = "job.cancel";
            stop.origin = caliper_builder::CommandOrigin::ui;
            stop.args = {{"job", id}};
            s->queue().submit(std::move(stop));
        }
    };
    jobs_tray_.clear_commands = [this] {
        if (auto* s = session_->session()) s->request_clear_finished_jobs();
    };
    // The library's and the workspace's pieces that the programs pin. The
    // host checks the hash against the pin itself, thus the lookup takes
    // the pinned version as its source holds it.
    program_host_.set_pieces([this](const caliper_builder::blueprint::PieceRef& ref)
                                 -> std::optional<caliper_builder::blueprint::Piece> {
        const caliper_builder::FoundPiece f =
            caliper_builder::find_piece(caliper_builder::PieceLibrary::builtin(), session_->workspace(), caliper_builder::blueprint::Blueprint{},
                                        ref.from, ref.name, ref.version);
        if (f.error) return std::nullopt;
        return f.piece;
    });
    // The scene panels' programs draw workspace pieces too.
    caliper_host::set_program_workspace([this] { return session_->workspace(); });

    // The widget agent's settings (builder/agent_settings.h): a popup
    // from ⌘K's Setup and the landing's ⌘, Agent, kept in widget-agent.json
    // in the app-data folder. A hidden app's key store is an in-memory one.
    {
        const caliper_host::AppWidgetEnv widget_env = caliper_host::app_widget_env(hidden_, std::string());
        caliper_host::AgentSettings::Options ao;
        ao.desktop_settings = &desktop_settings_;
        ao.settings_path = caliper::app_data_path("widget-agent.json");
        ao.cache_dir = caliper::app_data_dir();
        ao.python = widget_env.python;
        ao.source = widget_env.source;
        ao.keys = caliper_host::app_key_store(hidden_);
        ao.live_attached = [this] { return live_.attached(); };
        ao.log = [this](const std::string& e, const std::string& o, const std::string& d) { landing_.log(e, o, d); };
        // A hidden app must not probe a local model server on first run.
        if (!hidden_) ao.ollama_detect_url = "http://localhost:11434/v1";
        const std::string bundled_installer =
            caliper_host::find_bundled_installer(caliper::bundle_resources_dir());
        const char* env_demo_catalog = std::getenv(caliper_env::kDemoCatalog);
        if (!bundled_installer.empty() || !caliper::managed_python_executable().empty() ||
            (env_demo_catalog && *env_demo_catalog)) {
            ao.setup_runtime_dir = caliper::managed_runtime_dir();
            ao.installer_script = bundled_installer;
            ao.first_launch_path = caliper::app_data_path("first-launch.json");
            if (env_demo_catalog && *env_demo_catalog) {
                ao.demo_catalog_path = env_demo_catalog;
            }
        }
        agent_settings_.start(std::move(ao));
        // Its Permissions section: the modes of the side chat's agent and
        // of mcp clients, and the saved rules, through the session as the
        // person's own UI (design/command-layer.md, Agent permissions).
        namespace cb = caliper_builder;
        caliper_host::AgentPermissionHooks ph;
        auto who_of = [](const std::string& who) {
            return who == "mcp" ? cb::AgentPrincipal::mcp : cb::AgentPrincipal::chat;
        };
        const auto permissions = [this]() -> std::shared_ptr<const cb::FramePermissions> {
            auto* s = session_->session();
            const auto frame = s ? s->frame_snapshot() : nullptr;
            return frame ? frame->permissions : nullptr;
        };
        ph.mode = [permissions, who_of](const std::string& who) -> std::string {
            const auto view = permissions();
            if (!view) return "ask";
            return cb::agent_mode_name(view->agent_mode(who_of(who)));
        };
        ph.set_mode = [this, who_of](const std::string& who, const std::string& mode) {
            cb::Session* s = session_->session();
            const auto m = cb::agent_mode_from_name(mode);
            if (!s || !m) return;
            s->submit_window_action(cb::Session::WindowAction::set_mode, [this, s, principal = who_of(who), mode = *m] {
                const auto e = s->set_agent_mode(principal, mode);
                const auto label = principal == cb::AgentPrincipal::mcp ? "mcp mode" : "side chat mode";
                landing_.log(e ? "mode not set" : label, cb::agent_mode_label(mode), e.code);
                return e;
            });
        };
        ph.rules = [permissions]() {
            std::vector<std::pair<std::string, std::string>> out;
            if (const auto view = permissions())
                for (const cb::AgentRule& r : view->active.rules) out.push_back({r.agent, r.command});
            return out;
        };
        ph.note = [permissions]() -> std::string {
            const auto s = permissions();
            return s ? caliper_host::permission_save_note(*s) : std::string();
        };
        ph.revoke = [this](const std::string& agent, const std::string& command) {
            if (auto* s = session_->session())
                s->submit_window_action(cb::Session::WindowAction::remove_rule, [this, s, agent, command] {
                    const auto e = s->revoke_agent_rule({agent, command});
                    // After a failed save the rule stays removed in this session, and Settings shows the error.
                    if (e.code != caliper_codes::kPermissionsChanged) landing_.log("rule revoked", command, e ? e.code : agent);
                    return e;
                });
        };
        agent_settings_.set_permissions(std::move(ph));
        // Every page's status bar says so while Allow all is on, saved
        // and set only in the settings and the side chat's mode menu.
        set_host_status_flag([permissions]() -> std::string {
            const auto s = permissions();
            return s ? caliper_host::allow_all_status(*s) : std::string();
        });
    }
#endif
    // A workspace chosen with --workspace (or CALIPER_WORKSPACE) goes on
    // the recent projects as it opens; a reopened project opens at once.
    if (launch_.reopen && launch_.demo.empty()) so.chosen = true;
    if (so.chosen) remember_project(workspace_dir_);
    configure_workspace_session(std::move(so));
#if CALIPER_WITH_BUILDER
    if (!builtin_demos_.empty()) refresh_demo_python_state();
#endif
    reopen_at_launch();
}

// Wires session_, runner_, blueprint_page_, approvals_, and chat_ for `so`.
void CaliperApp::configure_workspace_session(caliper_host::AppSession::Options so) {
    caliper_host::AppSession::Hooks h = caliper_host::app_session_hooks();
    h.stop_workers = [this] {
        caliper_host::host_job_system().cancel_all();
#if CALIPER_WITH_BUILDER
        if (runner_) runner_->begin_shutdown();
#endif
    };
    h.workers_pending = [this] {
        // At Quit the instrument processes close together with the session, thus Quit does not wait for them twice.
        if (glfwWindowShouldClose(window_)) loader_->close_processes_for_quit();
#if CALIPER_WITH_BUILDER
        if (runner_ && runner_->shutdown_pending()) return true;
#endif
        return caliper_host::host_job_system().workers_pending();
    };
    h.detach = [this](const std::string& attachment) {
        if (!live_.attached() || (!attachment.empty() && attachment != live_.status().session)) return false;
        detach_live();
        return true;
    };
    h.stop_instrument = [this](const std::string& id) { return loader_->stop_process(id); };
#if CALIPER_WITH_BUILDER
    h.open_tab = [this](const std::string& id) { return blueprint_page_->open_tab(*session_, save_prompt_, id); };
    h.decide_save = [this](const std::string& question, caliper_builder::SaveAnswer answer) {
        return save_prompt_.answer(question, answer);
    };
#endif
    h.instruments_json = [this] { return listed_instruments_json(); };
    h.launch = [this](const std::string& id, const caliper_api::CommandSource& source) { return launch_by_id(id, source); };
    h.started_library = [this](const std::string& id) { return started_library(id); };
#if CALIPER_WITH_BUILDER
    h.shipped_run = [this](const std::string& script, const std::vector<std::string>& args) {
        return active_demo_ && !stream_demo_ &&
               caliper_host::is_shipped_run(*active_demo_, workspace_dir_, script, args);
    };
#endif
    if (!renderer_->window_capture_supported())
        h.capture_unavailable = caliper_host::WindowCaptures::unsupported(renderer_->name());
    h.request_capture = [this](caliper_api::CaptureContent content) {
        captures_.add(caliper_host::AppSession::kCaptureTicket, content);
    };
    h.log = [this](const std::string& e, const std::string& o, const std::string& d) { landing_.log(e, o, d); };
    h.log_own = [this](const std::string& e, const std::string& o, const std::string& d) { landing_.log_own(e, o, d); };
#if CALIPER_WITH_BUILDER
    so.events = workspace_events_.ring;
#endif
    session_->start(std::move(so), std::move(h));
    blueprint_page_->set_hidden(hidden_);
    // The attached script's run (design/instruments.md, Run Control in
    // App): run.state and the run commands act through the attachment,
    // and the blueprint page's scene panels draw its live scenes.
    session_->set_run_link(&run_link_);
#if CALIPER_WITH_BUILDER
    // The hosts of GPU programs: the programs run in the attached script,
    // and the blueprint runtime's scene panels draw the pieces.
    session_->set_program_host(&program_host_);
    blueprint_page_->set_script_statuses([this] { return program_host_.status(); });
    session_->set_draw_host(caliper_host::app_draw_status_host());
    // The model runner of Hosted Runs (design/hosted-runs.md): its runs
    // live in the workspace's runs folder, and run.list, run.start,
    // run.fork, run.stop and run.logs act through it.
    {
        caliper_runner::ModelRunner::Options ro;
        std::error_code ec;
        ro.workspace = std::filesystem::weakly_canonical(std::filesystem::path(session_->workspace()), ec).string();
        if (ec || ro.workspace.empty()) ro.workspace = session_->workspace();
        if (active_demo_ && !active_demo_->demo_dir.empty()) {
            ro.python = active_demo_->python;
            ro.python_source = "demo";
            ro.environment = active_demo_->environment;
            // The first run can download model weights before it publishes its link.
            ro.start_limit_s = 1800.0;
        }
        runner_ = std::make_unique<caliper_runner::ModelRunner>(ro);
        runner_->set_app_control(session_->run_control());
        session_->set_model_runner(runner_.get());
    }
#endif
    blueprint_page_->set_live_core([this] { return live_.core(); });
    // panel.render draws on an offscreen canvas that shares this
    // window's font atlas, made on the first call between two frames.
    session_->set_panel_renderer(caliper_host::BlueprintPage::make_panel_renderer([this] { return session_->session(); }));
    // The approval cards: a strip above the jobs tray on every page, and
    // a mark on the blueprint page's panel that a waiting edit changes. A
    // test decides through CALIPER_TEST_APPROVALS, read only when hidden.
    caliper_host::ApprovalTray::Hooks ah;
    ah.log = [this](const std::string& e, const std::string& o, const std::string& d) { landing_.log(e, o, d); };
    if (const char* d = std::getenv(caliper_env::kTestApprovals); d && hidden_) ah.decisions = d;
    approvals_->start(std::move(ah));
    blueprint_page_->set_panel_overlay([this](const std::string& id, const std::string& title, float x, float y, float w,
                                        float h, float strip) { approvals_->mark_panel(id, title, x, y, w, h, strip); });
    // The side chat (builder/chat_pane.h) on the blueprint page and the
    // live page. Its agent's caliper-mcp needs Caliper API: when the app
    // runs without --api, the chat starts it at its first message, on a
    // free loopback port with a new token and the API file.
    caliper_host::ChatPane::Options co;
    co.settings_path = caliper::app_data_path("side-chat.json");
    co.exe_dir = caliper::executable_dir();
#if CALIPER_WITH_BUILDER
    const caliper_host::AppWidgetEnv widget_env = caliper_host::app_widget_env(hidden_, std::string());
    co.python = widget_env.python;
    co.source = widget_env.source;
    co.cache_dir = widget_env.cache_dir;
#endif
    caliper_host::ChatPane::Hooks chh;
    // One of the two cases where the API starts without --api: the side
    // chat starts it for its agent's caliper-mcp, on 127.0.0.1 at a free
    // port (the server binds loopback only, and no setting chooses
    // another address), and stops it when the chat's agent ends or does not
    // start, unless Open in browser uses it too (api_for()).
    chh.start_api = [this](caliper_builder::Error* why, std::string* started) -> std::string {
        if (!api_for(ApiUser::chat, started)) {
            *why = {caliper_codes::kChatNoApi,
                    std::string(caliper_names::kProductHttpApiTitle) + " did not start: see Activity"};
            return {};
        }
        // The agent's own API file, with a token of the origin agent for
        // this session: never the person's token, nor the API file's.
        std::string reason;
        const std::string file = api_.issue_agent_file(&reason, "chat");
        if (file.empty())
            *why = {caliper_codes::kChatNoApiFile, "The app cannot make the API file of the agent: " + reason};
        return file;
    };
    chh.set_chat_turn = [this](const std::string& file, bool open) { return api_.set_chat_turn(file, open); };
    chh.end_api_file = [this](const std::string& file) { api_.revoke_agent_file(file); };
    chh.agent_ended = [this] {
        api_for_chat_ = false;
        if (!api_started_here_ || api_for_browser_ || !api_.running()) return;
        const std::string address = api_address();
        api_.stop();
        api_started_here_ = false;
        landing_.log("api stopped", address, "the side chat runs no agent");
        caliper_host::StderrLine() << "[chat] " << caliper_names::kProductHttpApiTitle << " stopped on " << address
                  << ": the side chat runs no agent";
    };
    chh.show_approval = [this](const std::string& id) { approvals_->point_to(id); };
    // The header's GPU note: a live run is attached.
    chh.live_attached = [this] { return live_.attached(); };
#if CALIPER_WITH_BUILDER
    // First-run local Ollama offer (or the chosen Ollama preset) for the side chat.
    chh.ollama_offer = [this]() -> std::optional<caliper_host::ChatPane::OllamaOffer> {
        if (agent_settings_.has_ollama_offer()) {
            const auto& o = agent_settings_.ollama_offer();
            if (!o.model.empty()) return caliper_host::ChatPane::OllamaOffer{o.base_url, o.model};
        } else if (agent_settings_.data().preset == "ollama") {
            const auto c = agent_settings_.choice();
            if (!c.model.empty() && caliper_host::agent_base_url_valid(c.base_url))
                return caliper_host::ChatPane::OllamaOffer{c.base_url, c.model};
        }
        return std::nullopt;
    };
    chh.use_ollama = [this] {
        if (agent_settings_.has_ollama_offer()) agent_settings_.accept_ollama_offer();
    };
#endif
    chh.log = [this](const std::string& e, const std::string& o, const std::string& d) { landing_.log(e, o, d); };
    chat_->start(std::move(co), std::move(chh));
    blueprint_page_->set_chat(chat_.get());
    // Open in browser on the blueprint page, and the names of a live view's
    // dims for the builder's Properties.
    blueprint_page_->set_open_in_browser([this](const std::string& instrument) { return open_in_browser(instrument); });
    blueprint_page_->set_dim_names([this](const std::string& id) { return providers_.dim_names(id); });
    // ⌘K's sidecar gets an API file of its own, with an agent token.
    caliper_host::BlueprintPage::ApiFiles af;
    af.issue = [this](caliper_builder::Error* why) -> std::string {
        if (!api_.running()) return {};
        std::string reason;
        const std::string file = api_.issue_agent_file(&reason, "widget");
        if (file.empty()) *why = {caliper_codes::kChatNoApiFile, reason};
        return file;
    };
    af.revoke = [this](const std::string& file) { api_.revoke_agent_file(file); };
    blueprint_page_->set_api_files(std::move(af));
#if CALIPER_WITH_BUILDER
    blueprint_page_->set_save_copy([this](const std::string& id, std::function<void()> save) { return save_prompt_.offer_save(*session_, id, std::move(save)); });
    blueprint_page_->set_agent_settings(&agent_settings_);
    // New Instrument, and the project's name on its page while no
    // instrument is open.
    blueprint_page_->set_new_instrument([this] { request_new_instrument(); });
#endif
    blueprint_page_->set_project_name(project_name());
    if (api_.running()) api_.set_command_gateway(session_->command_gateway());
}

// Open Project, New Project and a recent row's Open: the folder becomes
// the workspace after "Save changes to <name>?" has answered, as a demo
// launch does, and its workspace shows. The open project shows its
// workspace again (JetBrains brings the open project's window forward).
void CaliperApp::request_project(const std::string& folder, const char* from) {
    if (caliper_host::same_project(folder, workspace_dir_)) {
        show_open_workspace();
        return;
    }
    const std::string name = std::filesystem::path(folder).filename().string();
    save_prompt_.ask("open " + name, [this, folder, from = std::string(from)] {
        pending_project_ = folder;
        pending_project_from_ = from;
    });
}

// Opens `folder` as the workspace (VS Code: any folder opens), puts it on
// the recent projects and shows its workspace; a folder that is gone is
// said in the log, and the start screen stays.
void CaliperApp::open_project_now(const std::string& folder, const std::string& from) {
    std::error_code ec;
    if (!std::filesystem::is_directory(folder, ec)) {
        landing_.log("project not opened", home_relative(folder), "the folder is not there");
        return;
    }
    after_workspace_close([this, folder, from] {
        switch_workspace(folder, from);
        landing_.select_project(workspace_dir_);
        remember_project(workspace_dir_);
        show_project_workspace();
    });
}

// The open project's name: its demo's title for a demo's own workspace,
// else its folder's name.
std::string CaliperApp::project_name() const {
#if CALIPER_WITH_BUILDER
    if (active_demo_ && demo_workspace(workspace_dir_)) return active_demo_->title;
#endif
    return std::filesystem::path(workspace_dir_).filename().string();
}

// Opening a project lands in its workspace, as JetBrains, VS Code and Xcode
// open a project in its window: the instrument that its session had open,
// as JetBrains reopens the editors that were open; else its first
// instrument tab; a project with no instrument shows its workspace page
// with New Instrument. Once the session is open: the save prompt waits for
// it, and nothing is unsaved in a workspace that has just opened.
void CaliperApp::show_project_workspace() {
#if CALIPER_WITH_BUILDER
    session_->open_for_action();
    save_prompt_.ask("open " + project_name(), [this] { open_first_instrument(); }, {},
                     [this] { resume_project_instrument(); }, /*resume_workspace=*/true);
#else
    page_ = AppPage::Landing;
#endif
}

// The open project's workspace again, from the start screen: the open
// instrument's page, else as show_project_workspace(). It never asks to
// save. A command job leaves the open document available to the page.
void CaliperApp::show_open_workspace() {
    if (session_->session() &&
        caliper_host::BlueprintPage::has_open_blueprint(*session_))
        show_current_blueprint();
    else show_project_workspace();
}

// The session's instrument, unless an update removed or renamed it since:
// then the first tab, with no notice.
void CaliperApp::resume_project_instrument() {
    std::string id;
    caliper_host::SavePrompt::state(*session_, &id);
    if (!id.empty() && workspace_blueprint_entry(id) < 0) open_first_instrument();
    else show_current_blueprint();
}

// The project's first instrument tab, or its workspace page with no
// instrument when it has none.
void CaliperApp::open_first_instrument() {
    std::string first;
#if CALIPER_WITH_BUILDER
    first = caliper_builder::first_available(save_prompt_.instruments.tabs.list());
#endif
    if (first.empty()) {
        show_current_blueprint();
        return;
    }
    request_blueprint_open(first, {"ui"});
}

// Keep the current workspace and its providers alive through the last
// worker reply. Only the frame that observes the end can replace them.
void CaliperApp::after_workspace_close(std::function<void()> open) {
    if (next_workspace_ || glfwWindowShouldClose(window_)) return;
    next_workspace_ = std::move(open);
    session_->begin_close({caliper_builder::EndReason::normal, "The person changed the workspace."});
}

// Switches the active workspace cleanly between frames (never while an
// instrument or blueprint frame is in flight): tears down the previous
// session, runner, providers, and blueprint page in cleanup() order,
// rescans instruments for the new workspace, and opens the new session.
void CaliperApp::switch_workspace(const std::string& new_workspace, const std::string& from) {
#if CALIPER_WITH_BUILDER
    save_prompt_.instruments.reset();
    demo_run_request_ = {};
    demo_launch_run_id_.clear();
    demo_launch_without_child_.reset();
    pending_mnist_script_run_ = false;
    page_run_.reset();
    newest_run_.clear();
    page_run_failure_.reset();
    demo_runs_cache_.clear();
    if (from != "demo") {
        active_demo_.reset();
        demo_capture_ = {};
        demo_forks_attempted_.clear();
        program_host_.set_capture_blueprint({});
    }
#endif
    after_home_ = {};
    pending_home_ = false;
    if (page_ == AppPage::Instrument && active_instrument_ >= 0 && !leave_instrument_page()) {
        // Without a command queue the close has no worker step. Keep the
        // old instance until its last callback returns on this path too.
        caliper_host::host_job_system().cancel_all_and_join();
        leave_instrument_page();
    }
    if (page_ == AppPage::Blueprint) leave_blueprint_page();
#if CALIPER_WITH_BUILDER
    home_instrument_title_.clear();
#endif

    pending_blueprint_open_.clear();
    pending_mnist_script_open_ = false;
    mnist_script_open_inflight_ = false;
    demo_open_inflight_ = false;
    new_requested_ = false;
    new_pending_ = false;
    pending_drops_.clear();
    drop_new_asked_ = false;
    drop_new_error_.clear();
    instruments_saved_ = 0;
    blueprint_entry_.clear();
    agent_blueprint_note_.clear();

    chat_->shutdown();
    // Detach the previous command gateway under Server::Impl::mu and drain
    // any queued layer requests (answering 404) while keeping the listening
    // socket bound so ephemeral --api-port 0 ports and api.json stay valid.
    // Detaching the old session clears GatewayCore::im under its mutex so any
    // already-held PendingCommand answers command.shutdown without touching
    // the closed session.
    api_.set_command_gateway(nullptr);
    session_->set_panel_renderer(nullptr);
    providers_.close(*session_);
#if CALIPER_WITH_BUILDER
    close_runner();
#endif
    approvals_->close();
    blueprint_page_->leave();
    blueprint_page_->shutdown();
    detach_live();
    session_->set_run_link(nullptr);
#if CALIPER_WITH_BUILDER
    session_->set_program_host(nullptr);
    session_->set_draw_host(nullptr);
    program_host_.show({});
#endif
    session_ = std::make_unique<caliper_host::AppSession>(std::move(session_));

    // Join all host jobs before closing instruments so no worker thread can
    // touch freed instrument state (matching cleanup()).
    note_failed_jobs(workspace_events_.jobs());
    caliper_host::host_job_system().cancel_all_and_join();

    workspace_dir_ = new_workspace;
    workspace_events_.start();
    loader_->close_all();
    scan_instruments();

    blueprint_page_ = std::make_unique<caliper_host::BlueprintPage>();
    approvals_ = std::make_unique<caliper_host::ApprovalTray>();
    chat_ = std::make_unique<caliper_host::ChatPane>();

    caliper_host::AppSession::Options so = caliper_host::app_session_options(cl_, hidden_, nullptr);
    so.workspace = workspace_dir_;
    so.chosen = true;
    so.from = from;
    so.script.clear();
    so.results.clear();
    configure_workspace_session(std::move(so));
    session_->ensure_open();
}

// `path` relative to the workspace when it is in it, such as
// instruments/run42-dashboard/run42-dashboard.blueprint.toml; otherwise as
// home_relative() writes it.
std::string CaliperApp::workspace_relative(const std::string& path) const {
    namespace fs = std::filesystem;
    if (!workspace_dir_.empty()) {
        std::error_code ec;
        for (const bool canonical : {false, true}) {
            const fs::path p = canonical ? fs::weakly_canonical(path, ec) : fs::path(path);
            const fs::path w = canonical ? fs::weakly_canonical(workspace_dir_, ec) : fs::path(workspace_dir_);
            if (ec) break;
            const fs::path rel = p.lexically_relative(w);
            if (!rel.empty() && *rel.begin() != "..") return rel.generic_string();
        }
    }
    return home_relative(path);
}

// `path` with the user's home folder written as "~"; unchanged when it is
// not under home or home is unknown.
std::string CaliperApp::home_relative(const std::string& path) {
    const char* home = std::getenv(caliper::platform::home_variable());
    if (!home || !*home) return path;
    std::string h = home;
    while (h.size() > 1 && (h.back() == '/' || h.back() == '\\')) h.pop_back();
    if (path.compare(0, h.size(), h) != 0) return path;
    if (path.size() == h.size()) return "~";
    const char next = path[h.size()];
    if (next != '/' && next != '\\') return path;   // A sibling can share the home folder prefix.
    return "~" + path.substr(h.size());
}

// A demo's own workspace (under demos/ in the app-data folder), which does
// not enter the recent projects.
bool CaliperApp::demo_workspace(const std::string& dir) {
    const std::filesystem::path root = std::filesystem::path(caliper::demo_workspaces_root()).lexically_normal();
    const std::filesystem::path rel = std::filesystem::path(dir).lexically_normal().lexically_relative(root);
    return !rel.empty() && *rel.begin() != ".." && *rel.begin() != ".";
}

// Puts the workspace's folder first on the recent projects, unless it is a
// demo's own workspace.
void CaliperApp::remember_project(const std::string& dir) {
    recorded_project_ = dir;
    if (dir.empty() || demo_workspace(dir)) return;
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch()).count();
    queue_recent_update(dir, static_cast<int64_t>(now), false);
}

CaliperApp::RecentUpdates::RecentUpdates(const caliper_host::RecentProjects& value) : projects(value), worker([this] { run(); }) {}

CaliperApp::RecentUpdates::~RecentUpdates() {
    {
        std::lock_guard<std::mutex> lock(mutex);
        stopping = true;
    }
    wake.notify_one();
    worker.join();
}

void CaliperApp::RecentUpdates::run() {
    std::unique_lock<std::mutex> lock(mutex);
    for (;;) {
        wake.wait(lock, [this] { return stopping || (ready && !pending.empty()); });
        if (stopping) return;
        const RecentUpdate update = pending.front();
        lock.unlock();
        std::string why;
        bool busy = false;
        const bool ok = update.remove ? projects.remove(update.folder, &why, &busy)
                                      : projects.add(update.folder, update.opened, &why, &busy);
        lock.lock();
        if (busy) {
            // The next frame can retry. On quit, a held lock must not
            // delay shutdown or let later updates overtake this one.
            ready = false;
            continue;
        }
        pending.pop_front();
        completed.emplace_back(projects, ok ? std::string() : std::move(why));
    }
}

void CaliperApp::queue_recent_update(const std::string& folder, int64_t opened, bool remove) {
    if (!recent_updates_) recent_updates_ = std::make_unique<RecentUpdates>(recent_projects_);
    {
        std::lock_guard<std::mutex> lock(recent_updates_->mutex);
        recent_updates_->pending.push_back({folder, opened, remove});
    }
    recent_updates_->wake.notify_one();
}

void CaliperApp::poll_recent_updates() {
    if (!recent_updates_) return;
    std::deque<std::pair<caliper_host::RecentProjects, std::string>> done;
    bool retry = false;
    {
        std::lock_guard<std::mutex> lock(recent_updates_->mutex);
        done.swap(recent_updates_->completed);
        retry = !recent_updates_->ready && !glfwWindowShouldClose(window_);
        if (retry) recent_updates_->ready = true;
    }
    if (retry) recent_updates_->wake.notify_one();
    for (auto& result : done) {
        recent_projects_ = std::move(result.first);
        if (!result.second.empty()) landing_.log("recent projects not saved", "recent-projects.json", result.second);
    }
}

bool CaliperApp::recent_updates_pending() const {
    if (!recent_updates_) return false;
    std::lock_guard<std::mutex> lock(recent_updates_->mutex);
    return recent_updates_->ready && !recent_updates_->pending.empty();
}

} // namespace caliper_app
