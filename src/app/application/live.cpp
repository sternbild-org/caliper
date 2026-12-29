// The frame thread owns the live attachment, views and model runner.
// If a replacement fails, the app tries to restore the previous attachment.
#include "app/application/application.h"
#include "app/alive/alive_host.h"
#include "app/builder/chat_pane.h"
#include "app/pages/landing_screen.h"
#include "app/pages/page_capture.h"
#include "app/platform/desktop.h"
#include "app/shell/stderr_line.h"
#include "app/shell/stream_attach.h"
#include "compute/live/live_source.h"
#include "protocol/env_gen.h"
#include "runtime/embed/embed_core.h"
#include "runtime/live/live_attach.h"
#include "runtime/live/live_controls.h"
#include "runtime/live/live_net_source.h"
#include "runtime/live/live_views_state.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include "runtime/ui/window_bars.h"
#include "runtime/ui/work_area.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <imgui.h>
#include <imgui_internal.h>
#include <string>
#include <thread>
#include <utility>
#if CALIPER_WITH_BUILDER
#include "core/catalog/catalog_entry.h"
#include "core/error.h"
#include "core/runner/model_runner.h"
#include "core/session/event.h"
#include "core/session/session.h"
#include <cstring>
#include <nlohmann/json.hpp>
#endif

namespace caliper_app {

// The live page's run bar and selection details in the house style: key
// buttons, secondary labels, the dense booktabs table, and bronze for the
// shared selection's highlight.
static caliper_live::ControlsLook house_controls_look() {
    caliper_live::ControlsLook l;
    l.button = [](const char* label, bool enabled, const char* reason) {
        return sternbild::key_button("", label, enabled, reason);
    };
    l.label = [](const char* text) {
        ImGui::PushStyleColor(ImGuiCol_Text, sternbild::col::secondary);
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
    };
    l.begin_table = [](const char* id, int columns) { return sternbild::begin_table(id, columns); };
    l.end_table = [] { sternbild::end_table(); };
    l.header_row = [] { sternbild::table_header_row(); };
    l.text = sternbild::col::parchment;
    l.secondary = sternbild::col::secondary;
    l.faint = sternbild::col::faint;
    return l;
}

// The live views' headers in the house style: the info string in mono at the
// small size, the tools in the UI face at the small size, bronze for a
// pressed tool and the live dot.
static caliper_live_views::Look house_view_look() {
    caliper_live_views::Look l;
    l.mono = sternbild::fonts().mono;
    l.mono_size = sternbild::font_size::ui_small;
    l.small_size = sternbild::font_size::ui_small;
    l.text = sternbild::col::parchment;
    l.faint = sternbild::col::faint;
    l.rule = sternbild::col::rule;
    l.accent = sternbild::col::bronze;
    l.plot = sternbild::col::parchment;
    return l;
}

// Detach on the live page, after the frame that drew its views: the
// only way the person ends an attachment, apart from attaching another
// session. The live page goes Home; the blueprint's live sources go offline.
void CaliperApp::detach_live() {
#if CALIPER_WITH_BUILDER
    pending_stream_.reset();
    stream_demo_ = false;
#endif
    live_.detach();
    providers_.detach(live_);
#if CALIPER_WITH_BUILDER
    live_managed_run_.clear();
#endif
    note_live_events();   // "detached"
    if (page_ == AppPage::Live) {
        page_ = AppPage::Landing;
        glfwSetWindowTitle(window_, app_window_title().c_str());
    }
}

// ---- Live page --------------------------------------------------------

// An attach while a session is attached: the attached one again shows
// its live page; another replaces it, the attached one detached first
// (one attachment at a time). True when the attach should go on.
// One hosted core per process, so the attached session is detached
// before another is tried; what it was is kept in `previous`, so that a
// failed attach (a stale row, a refusal) can attach it again
// (restore_previous), and nothing is lost.
struct CaliperApp::Previous {
    bool attached = false;
    bool stream_demo = false;
    std::string session, url, script, run;
#if CALIPER_WITH_BUILDER
    std::string managed_run;
#endif
    int32_t pid = 0;
};

bool CaliperApp::make_room_for(const std::string& session, Previous* previous, bool keep_page) {
    if (!live_.attached()) return true;
    if (!session.empty() && session == live_.status().session) {
        if (!keep_page) show_live_page();
        return false;
    }
    previous->attached = true;
    previous->session = live_.status().session;
    previous->url = live_url_;
    previous->script = live_script_;
    previous->pid = live_pid_;
#if CALIPER_WITH_BUILDER
    previous->stream_demo = stream_demo_;
    stream_demo_ = false;
    if (session_->session()) previous->run = session_->session()->history().run();
    previous->managed_run.swap(live_managed_run_);
#endif
    // A second replacement must retain the last accepted session.
    if (live_previous_) *previous = *live_previous_;
    live_.detach();
    note_live_events();   // "detached"
    return true;
}

// After a failed attach: the session that was attached before, attached
// again, on the page shown now.
void CaliperApp::restore_previous(const Previous& p) {
    if (!p.attached) return;
#if CALIPER_WITH_BUILDER
    providers_.connect(*session_, live_, program_host_, p.run, p.managed_run.empty() ? p.url : std::string());
    const std::string managed = p.managed_run;
#else
    const std::string managed;
#endif
    auto restore = [this, p](std::unique_ptr<caliper_live::NetSource> source, std::string err) {
        if (!p.url.empty() && !source && err.empty()) return;
        if (!err.empty() || !(p.url.empty() ? live_.attach(renderer_.get(), p.session, &err)
                                             : live_.adopt_stream(renderer_.get(), p.url, std::move(source), &err))) {
            landing_.log("attach failed", p.script, err);
            return;
        }
#if CALIPER_WITH_BUILDER
        live_managed_run_ = p.managed_run;
        stream_demo_ = p.stream_demo;
#endif
        caliper_live_views::set_look(live_.core(), house_view_look());
        const auto& st = live_.status();
        live_script_ = live_display_text(st.script, p.script);
        live_pid_ = st.pid ? st.pid : p.pid;
        live_url_ = p.url;
        note_live_events();
    };
    if (p.url.empty()) restore({}, {});
    else begin_stream(p.url, managed, true, std::move(restore));
}

// Shows the line of the attach until `ready` runs, and Cancel at the control that started it when `cancels`.
void CaliperApp::begin_stream(const std::string& link, const std::string& managed, bool cancels,
                              caliper_live::Attachment::StreamReady ready) {
    live_.cancel_stream();   // the attach that this one replaces clears its own line
    std::function<bool()> producer_runs;
    bool history = false;
#if CALIPER_WITH_BUILDER
    history = session_->session() != nullptr;
    if (runner_ && !managed.empty()) producer_runs = runner_->process_check(managed);
#endif
    std::function<void()> cancel;
    if (cancels) cancel = [this] { live_.cancel_stream(); };
    landing_.set_attaching(link, std::move(cancel));
    live_.begin_stream(renderer_.get(), link, history, std::move(producer_runs),
                       [this, ready = std::move(ready)](std::unique_ptr<caliper_live::NetSource> source, std::string err) {
                           landing_.set_attaching({});
                           ready(std::move(source), std::move(err));
                       });
}

// The landing's Attach (and CALIPER_AUTOATTACH): attach through a hosted
// core over this window's renderer and open the live page. A refusal (the
// session went, no Metal device) stays on the landing and says why in
// Activity. The script's own answer comes in a later poll (attach_refused).
void CaliperApp::attach_session(const std::string& token) {
#if CALIPER_WITH_BUILDER
    // Replacement owns a separate teardown. The row token stays in the local handler.
    if (auto* s = session_->session(); s && !live_.attached()) {
        s->submit_window_action(caliper_builder::Session::WindowAction::attach, [this, token] {
            attach_session_now(token);
            return caliper_builder::Error{};
        });
        return;
    }
#endif
    attach_session_now(token);
}

void CaliperApp::attach_session_now(const std::string& token) {
    live_.cancel_stream();
    Previous previous;
    if (!make_room_for(token, &previous)) return;
    const int i = sessions_.find(token);
    const caliper_live::SessionEntry* e = i >= 0 ? &sessions_.sessions()[(size_t)i] : nullptr;
    const std::string script = live_display_text(e ? e->script : std::string(), token);
    std::string err;
#if CALIPER_WITH_BUILDER
    providers_.connect(*session_, live_, program_host_, token);
#endif
    if (!live_.attach(renderer_.get(), token, &err)) {
        landing_.log("attach failed", script, err);
        caliper_host::StderrLine() << "[live] attach failed: " << script << ": " << err;
        restore_previous(previous);
        return;
    }
#if CALIPER_WITH_BUILDER
    page_run_failure_.reset();
#endif
    caliper_live_views::set_look(live_.core(), house_view_look());
    const auto& st = live_.status();
    live_script_ = live_display_text(st.script, script);
    live_pid_ = st.pid ? st.pid : (e ? e->pid : 0);
    frame_tick_t_ = 0.0;
    page_ = AppPage::Live;
    set_live_title();
    if (previous.attached) live_previous_ = std::make_shared<const Previous>(std::move(previous));
    note_live_events();
}

// The script refused the attach, for example because another viewer has the
// session: the live page goes back to the landing, which says why in Activity,
// and the session before it is attached again.
void CaliperApp::attach_refused() {
#if CALIPER_WITH_BUILDER
    providers_.detach(live_);
#endif
    landing_.log("attach failed", live_script_, live_.refusal());
    live_url_.clear();
    if (page_ == AppPage::Live) {
        page_ = AppPage::Landing;
        glfwSetWindowTitle(window_, app_window_title().c_str());
    }
    // A stream that the person asked for in the meantime goes before the stream of the last page.
    const auto previous = std::exchange(live_previous_, nullptr);
    if (previous && (previous->url.empty() || !live_.opening_stream())) restore_previous(*previous);
}

// --url: the stream to attach to once the app has started.
void CaliperApp::attach_at_start(const std::string& link) {
    caliper_host::StderrLine() << "[live] attaching to " << link.substr(0, link.find('?'));
    attach_stream(link);
}

// The attach pane's stream link (wire protocol v3, live_net_source.h):
// attach through a hosted core as for a session; a refusal (nothing
// listens, a wrong token) stays on the landing and says why in Activity.
// The link holds the session token, so only the part before '?' is shown.
void CaliperApp::attach_stream(const std::string& link) {
    attach_stream(caliper_host::StreamAttachRequest{link});
}

void CaliperApp::attach_stream(caliper_host::StreamAttachRequest request) {
#if CALIPER_WITH_BUILDER
    if (auto* s = session_->session(); s && !live_.attached()) {
        const auto link = request.link;
        s->submit_window_action(caliper_builder::Session::WindowAction::attach,
            [this, request = std::move(request)]() mutable {
                start_stream_request(std::move(request));
                return caliper_builder::Error{};
            }, link);
        return;
    }
#endif
    start_stream_request(std::move(request));
}

void CaliperApp::start_stream_request(caliper_host::StreamAttachRequest request) {
#if CALIPER_WITH_BUILDER
    // Set Retention before the network source subscribes to its views.
    // A pending stream can replace the workspace. Preserve the
    // current attachment until outstanding commands have an end.
    if (!session_->ready_for_stream()) {
        pending_stream_ = std::move(request);
        caliper_host::StderrLine() << "[live] stream request deferred";
        session_->ensure_open();
        return;
    }
#endif
    attach_stream_now(std::move(request));
}

void CaliperApp::attach_stream_now(caliper_host::StreamAttachRequest request) {
    // Managed runs supply the blueprint panels without taking over their page. A C++ instrument keeps its page
    // until the person leaves it.
    const auto keeps_page = [this, request] {
        return page_ == AppPage::Instrument ||
               request.keeps_page(page_ == AppPage::Blueprint, !pending_blueprint_open_.empty() || demo_open_inflight_);
    };
    const auto& link = request.link;
    std::string session;
    for (const auto& row : sessions_.sessions())
        if (row.stream_url == link) {
            session = row.session;
            break;
        }
    if (live_.attached() && (link == live_url_ || (!session.empty() && session == live_.status().session))) {
        if (!keeps_page()) show_live_page();
        return;
    }
    const std::string shown = link.substr(0, link.find('?'));
    std::string managed;
#if CALIPER_WITH_BUILDER
    if (runner_) managed = runner_->run_for_stream(link);
#endif
    auto finish = [this, request, shown, managed, session, keeps_page](std::unique_ptr<caliper_live::NetSource> source,
                                                                     std::string err) {
        const bool keep_page = keeps_page();   // the person can go to another page while the attach waits
#if CALIPER_WITH_BUILDER
        const bool page_run = !managed.empty() && page_run_ && *page_run_ == managed;
        if (!source && err.empty() && page_run) page_run_.reset();
        // The Runs pane shows the end of a run that the person stops.
        if (!source && runner_ && runner_->stopping(managed)) err.clear();
#endif
        if (!source && err.empty()) return;
        const auto& link = request.link;
        Previous previous;
        if (source) {
            // Only a server that answered can replace the workspace.
            if (!make_room_for(session, &previous, keep_page)) return;
#if CALIPER_WITH_BUILDER
            providers_.connect(*session_, live_, program_host_,
                               managed.empty() ? caliper_live::stream_run(link, {}) : managed,
                               managed.empty() ? link : std::string());
#endif
            live_.adopt_stream(renderer_.get(), link, std::move(source), &err);
        }
        if (!err.empty()) {
#if CALIPER_WITH_BUILDER
            // The page reads the failure of a process that ended from its run.
            if (page_run && runner_ && runner_->process_check(managed)()) {
                page_run_.reset();
                page_run_failure_ = {err, "Caliper App did not attach to the run."};
            }
#endif
            landing_.log("attach failed", shown, err);
            caliper_host::StderrLine() << "[live] attach failed: " << shown << ": " << err;
            restore_previous(previous);
            return;
        }
#if CALIPER_WITH_BUILDER
        live_managed_run_ = managed;
        page_run_failure_.reset();
        stream_demo_ = request.intent == caliper_host::StreamAttachIntent::Demo;
#endif
        caliper_live_views::set_look(live_.core(), house_view_look());
        const auto& st = live_.status();
        live_script_ = live_display_text(st.script, st.session.empty() ? shown : st.session);
        live_pid_ = st.pid;
        live_url_ = link;
        frame_tick_t_ = 0.0;
        if (!keep_page) page_ = AppPage::Live;
        if (page_ == AppPage::Live) set_live_title();
        if (previous.attached) live_previous_ = std::make_shared<const Previous>(std::move(previous));
        note_live_events();
    };
    begin_stream(link, managed, request.intent == caliper_host::StreamAttachIntent::Explicit, std::move(finish));
}

void CaliperApp::autoattach() {
    sessions_.refresh();
    const int i = sessions_.find_pid(autoattach_pid_);
    if (i < 0) return;
    const caliper_live::SessionEntry& e = sessions_.sessions()[(size_t)i];
    if (!caliper_live::can_attach(e)) return;
    autoattach_pid_ = 0;
    const std::string token = e.session;
    // The script chose this ID, and no attached stream gives its display text yet.
    caliper_live::StreamUrl link;
    std::string error;
    caliper_live::parse_stream_url(e.stream_url, &link, &error);
    const std::string shown = caliper_net::holds_token(token, link.token) ? link.display : token;
    caliper_host::StderrLine() << "[autoattach] " << shown;
    landing_.log("autoattach", shown);
    if (!e.stream_url.empty()) attach_stream(e.stream_url);   // a caliper.serve() stream
    else attach_session(token);
}

// Live Page (F5) on the landing (or Enter on the attached session's row of
// F4): the live page of the attached session, which never detached.
void CaliperApp::show_live_page() {
    if (!live_.attached() || page_ != AppPage::Landing) return;
    // F5, the current row and its stream link all show the same attachment.
    session_->request_page(AppPage::Live, [this] {
        if (!live_.attached() || page_ != AppPage::Landing) return;
        frame_tick_t_ = 0.0;
        page_ = AppPage::Live;
        set_live_title();
    });
}

// Home from the live page, after the frame that drew its views. The
// session stays attached, its views polled for the catalog's live
// sources, until the person detaches it (Detach on the live page) or
// attaches another; Live Page (F5) on the landing comes back to it.
void CaliperApp::leave_live_page() {
    page_ = AppPage::Landing;
    glfwSetWindowTitle(window_, app_window_title().c_str());
    landing_.log_own("home", live_script_);
}

void CaliperApp::set_live_title() {
    std::string detail = live_script_ + " (pid " + std::to_string(live_pid_) + ")";
    if (live_.attached() && !live_.status().alive && !live_.status().pending)
        detail += std::string(" - ") + caliper_live::ended_session_words(live_.status().lost);
    glfwSetWindowTitle(window_, app_window_title(detail).c_str());
}

// The live page draws at up to 60 fps, like caliper-viewer's 60 Hz timer:
// instead of drawing at the display's rate (120 Hz on ProMotion), the loop
// waits out the rest of each 1/60 s for events, so attaching costs the
// training script's GPU no more than the standalone viewer does. A hidden
// or occluded window waits the same way on every page.
void CaliperApp::wait_for_frame_tick() {
    constexpr double kFrame = 1.0 / 60.0;
    const double next = frame_tick_t_ + kFrame;
    // glfwWaitEventsTimeout dispatches callbacks during the wait. Leave events queued
    // until the renderer finishes its display wait and can consume them immediately.
    for (double t = glfwGetTime(); t < next; t = glfwGetTime())
        std::this_thread::sleep_for(std::chrono::duration<double>(next - t));
    frame_tick_t_ = glfwGetTime();
}

// The live page: the session's views as windows on a docked desktop like
// the instrument page's (they tile into the work area on first appearance
// and can be moved, resized or docked; the layout persists in imgui.ini),
// under the same page bar and status bar. Home goes to the landing with
// the session still attached; Detach ends the attachment. Both act after
// the frame.
void CaliperApp::draw_live_page(caliper_host::PageCapture* capture) {
    const auto& st = live_.status();
    bool go_back = false;
    bool detach = false;
    // Dev hook: CALIPER_HOME_AFTER=<sec>, as on the instrument page: Home
    // once, N sec after the live page first opened; the session stays
    // attached, and the live page opened again (F5) stays.
    if (const char* ha = std::getenv(caliper_env::kHomeAfter)) {
        static double page_t0 = -1.0;
        static bool fired = false;
        if (page_t0 < 0) page_t0 = glfwGetTime();
        if (!fired && glfwGetTime() - page_t0 >= std::atof(ha)) go_back = fired = true;
    }

    // The page bar has the name of the script as its title.
    caliper_ui::PageBarInput bar;
    bar.leading = {{"page:home", "Home"}, {"page:detach", "Detach"}};
    bar.title = live_script_;
#if CALIPER_WITH_BUILDER
    if (can_open_live_mnist()) bar.actions.push_back({"live:mnist", "Open MNIST Demo"});
#endif
    if (caliper_host::ChatPane::built()) bar.actions.push_back(chat_->bar_action());
    if (blueprint_ui_) bar.drawn = [this](const std::string& name) { blueprint_ui_->remember_page_item(name); };
    caliper_ui::BarItems items;
    const std::string action = caliper_ui::draw_page_bar(bar, items).action;
    if (action == "page:home") go_back = true;
    if (action == "page:detach") detach = true;
    if (action == "page:chat") chat_->toggle();
#if CALIPER_WITH_BUILDER
    if (action == "live:mnist")
        save_prompt_.ask("open MNIST", [this, session = st.session] { pending_mnist_session_ = session; });
#endif

    // The run bar (wire protocol 3.1) under the page bar, for a stream:
    // the run state, pause, resume and step, the script's parameters and
    // actions, and why they are off when they are.
    caliper_live::RunControls* rc = live_.controls();
    caliper_live::ControlsLook look = house_controls_look();
    look.submit = session_->run_bar_submit();
    if (rc) {
        sternbild::control_bar_begin();
        caliper_live::draw_run_bar(*rc, look, ImGui::GetContentRegionAvail().x);
        sternbild::control_bar_end();
    }

    // Status bar: the machine, then the session's facts.
    using caliper_ui::StatusFact;
    std::vector<caliper_ui::StatusItem> status = host_status_items(renderer_->name());
    for (auto& item : caliper_alive::host_alive_status_items(false)) status.push_back(std::move(item));
    // The state of the session. The live diamond is filled and breathes while the script runs and is outlined once
    // it has gone (SPEC §6.5). SESSION ENDED and SESSION LOST are in capitals, in parchment, as the jobs tray writes
    // FAILED (bronze stays for focus and selection).
    const char* const waiting = live_url_.empty() ? "waiting for the script to answer" : "waiting for the session to start";
    const char* const state = st.lost ? "SESSION LOST" : !st.alive ? "SESSION ENDED" : st.pending ? waiting : "live";
    constexpr float kStateMark = 8.0f;
    const float state_gap = sternbild::metric::gap * 0.5f;
    ImGui::PushFont(sternbild::fonts().ui, sternbild::font_size::ui_small);
    const float state_width = kStateMark + state_gap + ImGui::CalcTextSize(state).x;
    ImGui::PopFont();
    status.push_back({StatusFact::run, {}, {}, {}, sternbild::col::secondary, state_width, [&] {
        ImGui::Dummy(ImVec2(kStateMark, ImGui::GetFrameHeight()));
        const bool running = st.alive && !st.pending;
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        const float phase = (float)std::fmod(ImGui::GetTime(), 2.4) / 2.4f;
        const float alpha = running ? 0.725f + 0.275f * std::cos(phase * 6.2831853f) : 1.0f;
        sternbild::diamond(ImGui::GetWindowDrawList(),
                           ImVec2(std::floor((mn.x + mx.x) * 0.5f), std::floor((mn.y + mx.y) * 0.5f)), 4.0f,
                           sternbild::with_alpha(sternbild::col::parchment, (int)(255.0f * alpha)), running);
        ImGui::SameLine(0.0f, state_gap);
        ImGui::PushStyleColor(ImGuiCol_Text, st.alive ? sternbild::col::secondary : sternbild::col::parchment);
        ImGui::TextUnformatted(state);
        ImGui::PopStyleColor();
        if (blueprint_ui_) blueprint_ui_->remember_page_item("live:state");
        return ImRect(mn, ImGui::GetItemRectMax());
    }});
    const auto fact = [&](StatusFact kind, const char* format, auto value) {
        char text[64];
        std::snprintf(text, sizeof text, format, value);
        status.push_back({kind, text});
    };
    if (!st.alive)
        status.push_back({StatusFact::measurement, st.lost ? "The script stopped unexpectedly. Its last frames stay."
                                                           : "The script has exited. Its last frames stay."});
    fact(StatusFact::workspace, "pid %d", live_pid_);
    fact(StatusFact::sources, st.views == 1 ? "%d view" : "%d views", st.views);
    if (st.fps > 0.0) fact(StatusFact::measurement, "%.0f fps", st.fps);
    if (st.rtt_ms) fact(StatusFact::measurement, "%.2f ms RTT", *st.rtt_ms);
    else if (st.latency_ms > 0.0) fact(StatusFact::measurement, "%.0f ms to screen", st.latency_ms);
    sternbild::status_bar_begin();
    caliper_ui::draw_status_items(status, items);
    sternbild::status_bar_end();
    jobs_tray_.draw();   // above the status bar while it is open
    chat_->draw_column();   // the side chat's column at the right, while open

    // Its own dock space id, so the instrument page's docked layout never
    // shows through on this page (and the reverse). The views tile the
    // work area the bars leave this frame.
    const ImRect area = caliper_host::work_area();
    {
        // What the script shows. The launch log, the bars, the tray and the chat stay out of a page capture.
        caliper_host::PageCapture::Scope content(capture);
        caliper_host::dock_space_over_work_area(ImGui::GetID("caliper_live_dockspace"),
                                                ImGuiDockNodeFlags_PassthruCentralNode);
        // The selection's details take a pane at the right edge while a
        // selection has them; the views tile what is left.
        float views_w = area.GetWidth();
        if (rc && rc->details()) {
            const float pane_w = std::floor(std::min(380.0f, area.GetWidth() * 0.4f));
            views_w -= pane_w;
            ImGui::SetNextWindowPos(ImVec2(area.Min.x + views_w, area.Min.y));
            ImGui::SetNextWindowSize(ImVec2(pane_w, area.GetHeight()));
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                           ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;
            if (ImGui::Begin("##caliper_live_selection", nullptr, flags)) {
                const caliper_live::LinkedSelection* sel = rc->details();
                sternbild::pane_header("Selection", sel->space.c_str(), nullptr, false);
                caliper_live::draw_selection_details(*rc, look);
            }
            ImGui::End();
        }
        live_.draw(area.Min.x, area.Min.y, views_w, area.GetHeight(),
                   ImGui::GetIO().DisplayFramebufferScale.x);
    }
    caliper_alive::draw_host_launch_log_overlay(area);

    if (detach) pending_detach_ = true;
    else if (go_back) pending_live_home_ = true;
}

// The App keeps the display name for the Event Log and stderr through Detach.
std::string CaliperApp::live_display_text(const std::string& text, const std::string& fallback) const {
    if (auto* net = dynamic_cast<caliper_live::NetSource*>(caliper_live_stream(live_.core())))
        return net->display_text(text, fallback);
    // A session on this machine has no token of its own, and its script can name a link of a stream.
    return text.empty() || caliper_net::holds_token(text, {}) ? fallback : text;
}

// What the live page's controls did (live_controls.h), one stderr line
// each like [live] attached, for headless runs and tests.
void CaliperApp::note_control_lines() {
    caliper_live::RunControls* rc = live_.controls();
    if (!rc) return;
    // A completed line can include a current, pending or accepted text value.
    for (const std::string& line : rc->take_log())
        caliper_host::StderrLine() << "[live] " << live_display_text(line, caliper_live::RunControls::kPrivateLine);
}

// The picks and selections a person makes in the live views outside a
// blueprint go to the agent's events.wait as events without a panel
// (design/instruments.md, Event Feeds). Each attachment has a core of its
// own, so the tap is set at each attach.
void CaliperApp::tap_live_events() {
#if CALIPER_WITH_BUILDER
    caliper_live_set_event_tap(live_.core(), [this](const caliper_live_views::LiveEvent& e) {
        caliper_builder::Session* s = session_->session();
        if (!s) return;
        caliper_builder::Event ev;
        ev.kind = std::strcmp(e.type, "pick") == 0 ? caliper_builder::EventKind::pick
                                                   : caliper_builder::EventKind::select;
        ev.view = e.view;
        ev.origin = "ui";
        ev.fields = nlohmann::json::parse(e.detail, nullptr, false);
        if (!ev.fields.is_object()) ev.fields = nlohmann::json::object();
        s->events().push(std::move(ev));
    });
#endif
}

// The attachment's transitions as Activity rows (and one stderr line
// each, like [autoattach], for headless runs): attached; session ended or
// session lost (the page keeps its last frames);
// detached (Detach, another session attached, or quitting).
void CaliperApp::note_live_events() {
    using Event = caliper_live::Attachment::Event;
    bool refused = false;
    for (const Event ev : live_.take_events()) {
        const std::string pid = "pid " + std::to_string(live_pid_);
        const char* what = "";
        switch (ev) {
            case Event::Attached:
                what = "attached";
                landing_.log(what, live_script_, pid);
                tap_live_events();
                break;
            case Event::Refused:
                what = "attach failed";
                refused = true;
                break;
            case Event::Ended:
                what = caliper_live::ended_session_words(live_.status().lost);
                landing_.log(what, live_script_,
                             live_.status().lost ? "The script (" + pid + ") stopped unexpectedly. Its last frames stay."
                                                 : pid + " exited; last frames kept");
                if (page_ == AppPage::Live) set_live_title();
                break;
            case Event::Detached:
                what = "detached";
                landing_.log(what, live_script_, pid);
                live_url_.clear();
                break;
        }
        if (ev == Event::Refused)
            caliper_host::StderrLine() << "[live] " << what << ": " << live_script_ << ": " << live_.refusal();
        else
            caliper_host::StderrLine() << "[live] " << what << ": " << live_script_ << " (" << pid << ")";
    }
    if (refused) attach_refused();
    else if (!live_.attached() || !live_.status().pending) live_previous_.reset();
}

#if CALIPER_WITH_BUILDER
// The model runner between two frames (design/hosted-runs.md): once the
// session is adopted, its run sources join the catalog and the data
// sources and its runner events go to the session's ring; then a managed
// run that became ready, or that a run command named, is attached.
void CaliperApp::frame_runner() {
    if (!runner_) return;
    if (!runner_session_) {
        caliper_builder::Session* s = session_->session();
        if (s) {
            const caliper_builder::Error e = s->catalog().add_provider("runs", runner_->catalog_provider());
            if (!e.ok()) caliper_host::StderrLine() << "[session] run sources: " << e.message;
            s->data_sources().set(caliper_builder::CatalogKind::run, runner_->data_source());
            runner_->set_event_sink(&s->events());
            runner_session_ = s;
        }
    }
    const std::string next = providers_.next_run(*runner_, live_, live_url_);
    if (next.empty()) return;
    attach_stream(caliper_host::StreamAttachRequest{next, caliper_host::StreamAttachIntent::Managed});
}

// Before the session closes: the session lets go of the runner, and the
// runner ends every child by its process id, so that none outlives the app.
void CaliperApp::close_runner() {
    demo_runs_cache_.clear();
    if (!runner_) return;
    if (runner_session_ && runner_session_ == session_->session()) {
        runner_session_->catalog().remove_provider("runs");
        runner_session_->data_sources().set(caliper_builder::CatalogKind::run, nullptr);
    }
    runner_->shutdown();
    runner_->set_event_sink(nullptr);
    runner_session_ = nullptr;
    session_->set_model_runner(nullptr);
    runner_->set_app_control(nullptr);
    runner_.reset();
}
#endif

} // namespace caliper_app
