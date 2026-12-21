// Connect a workspace session to its desktop services.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/api/command_gateway.h"
#include "app/api/window_captures.h"
#include "app/builder/app_hooks.h"
#include "app/builder/app_session.h"
#include "app/builder/approval_cards.h"
#include "app/builder/blueprint_page.h"
#include "app/builder/chat_pane.h"
#include "app/pages/landing_screen.h"
#include "app/shell/stderr_line.h"
#include "cli/cli.h"
#include "core/names_gen.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include <cstdlib>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#if CALIPER_WITH_BUILDER
#include "app/builder/agent_settings.h"
#include "app/builder/inline_chat_app.h"
#include "app/shell/demo_workspace.h"
#include "cli/cli_setup.h"
#include "core/blueprint/blueprint.h"
#include "core/commands/permissions.h"
#include "core/error.h"
#include "core/runner/model_runner.h"
#include "core/session/piece_commands.h"
#include "core/session/piece_library.h"
#include "core/session/session.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <system_error>
#endif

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
        // First-run local-only Ollama detection: on normal runs probe the
        // default loopback address; in --hidden test mode probe only when
        // CALIPER_TEST_OLLAMA_URL names a local test server.
        if (!hidden_) {
            ao.ollama_detect_url = "http://localhost:11434/v1";
        } else if (const char* u = std::getenv(caliper_env::kTestOllamaUrl); u && *u) {
            ao.ollama_detect_url = u;
        }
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
        ph.mode = [this, who_of](const std::string& who) -> std::string {
            cb::Session* s = session_->session();
            if (!s) return "ask";
            return cb::agent_mode_name(s->agent_mode(who_of(who)));
        };
        ph.set_mode = [this, who_of](const std::string& who, const std::string& mode) {
            cb::Session* s = session_->session();
            const auto m = cb::agent_mode_from_name(mode);
            if (!s || !m) return;
            const cb::Error e = s->set_agent_mode(who_of(who), *m);
            landing_.log(e ? "mode not set" : (who == "mcp" ? "mcp mode" : "side chat mode"), cb::agent_mode_label(*m),
                         e ? e.code : "");
        };
        ph.rules = [this]() {
            std::vector<std::pair<std::string, std::string>> out;
            if (cb::Session* s = session_->session())
                for (const cb::AgentRule& r : s->saved_agent_rules()) out.push_back({r.agent, r.command});
            return out;
        };
        ph.note = [this]() -> std::string {
            cb::Session* s = session_->session();
            return s ? caliper_host::permission_save_note(*s) : std::string();
        };
        ph.revoke = [this](const std::string& agent, const std::string& command) {
            if (cb::Session* s = session_->session(); s && s->revoke_agent_rule({agent, command}))
                landing_.log("rule revoked", command, agent);
        };
        agent_settings_.set_permissions(std::move(ph));
        // Every page's status bar says so while Allow all is on, saved
        // and set only in the settings and the side chat's mode menu.
        set_host_status_flag([this]() -> std::string {
            cb::Session* s = session_->session();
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
    builtin_demos_ = caliper_host::discover_builtin_demos(caliper::shipped_examples_dir());
    if (!builtin_demos_.empty()) refresh_demo_python_state();
#endif
    reopen_at_launch();
}

// Wires session_, runner_, blueprint_page_, approvals_, and chat_ for `so`.
void CaliperApp::configure_workspace_session(caliper_host::AppSession::Options so) {
    caliper_host::AppSession::Hooks h = caliper_host::app_session_hooks();
    h.stop_instrument = [this](const std::string& id) { return loader_->stop_process(id); };
    h.instruments_json = [this] { return listed_instruments_json(); };
    h.launch = [this](const std::string& id, const caliper_api::CommandSource& source) { return launch_by_id(id, source); };
    if (!renderer_->window_capture_supported())
        h.capture_unavailable = caliper_host::WindowCaptures::unsupported(renderer_->name());
    h.request_capture = [this] { captures_.add(caliper_host::AppSession::kCaptureTicket); };
    h.log = [this](const std::string& e, const std::string& o, const std::string& d) { landing_.log(e, o, d); };
    h.log_own = [this](const std::string& e, const std::string& o, const std::string& d) { landing_.log_own(e, o, d); };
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
    // another address), and stops it when the chat's agent ends, unless
    // Open in browser uses it too (api_for()).
    chh.start_api = [this](std::string* why, std::string* started) -> std::string {
        if (!api_for(ApiUser::chat, started)) {
            *why = "see Activity";
            return {};
        }
        // The agent's own API file, with a token of the origin agent for
        // this session: never the person's token, nor the API file's.
        return api_.issue_agent_file(why, "chat");
    };
    chh.set_chat_turn = [this](const std::string& file, bool open) { return api_.set_chat_turn(file, open); };
    chh.end_api_file = [this](const std::string& file) { api_.revoke_agent_file(file); };
    chh.agent_ended = [this] {
        api_for_chat_ = false;
        if (!api_started_here_ || api_for_browser_ || !api_.running()) return;
        const std::string address = api_address();
        api_.stop();
        api_started_here_ = false;
        landing_.log("api stopped", address, "the side chat's agent ended");
        caliper_host::StderrLine() << "[chat] " << caliper_names::kProductHttpApiTitle << " stopped on " << address
                  << ": the side chat's agent ended";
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
    af.issue = [this]() -> std::string {
        std::string why;
        return api_.running() ? api_.issue_agent_file(&why, "widget") : std::string();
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
