// CaliperApp owns the desktop, window and input on the frame thread.
// Initialization returns false if the window or renderer cannot start.
#include "app/application/application.h"
#include "app/application/window_input.h"
#include "app/application/window_title.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/platform/background_process.h"
#include "app/shell/stderr_line.h"
#include "core/jobs/job_system.h"
#include "core/names_gen.h"
#include "core/platform/mouse_latency.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include "runtime/embed/core_lifecycle.h"
#include "runtime/embed/embed_core.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/live/live_ui_driver.h"
#include "runtime/ui/dock_layout.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#if CALIPER_WITH_BUILDER
#include "app/application/demo_feature_probe.h"
#endif
#if defined(__APPLE__)
#include "app/platform/desktop_menu.h"
#endif
#if defined(__APPLE__) && CALIPER_WITH_BUILDER
#include "app/builder/builder_pane.h"
#endif

std::string app_window_title(const std::string& detail) {
    std::string title(caliper_names::kProductAppTitle);
    if (!detail.empty()) {
        title += " - ";
        title += detail;
    }
    return title;
}

void zoom_shortcuts(sternbild::DesktopZoom& zoom) {
    // ImGui maps Command to Ctrl on macOS. The main keyboard's plus
    // sign is Shift+Equal. Exact chords leave unmodified text and tabs alone.
    auto pressed = [](ImGuiKey key) { return ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | key); };
    if (pressed(ImGuiKey_0) || pressed(ImGuiKey_Keypad0))
        zoom.half_steps = zoom.default_steps;
    else if (pressed(ImGuiKey_Equal) || ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Equal) ||
             pressed(ImGuiKey_KeypadAdd) || pressed(ImGuiKey_KeypadEqual))
        zoom.half_steps = std::min(zoom.maximum, zoom.half_steps + 1);
    else if (pressed(ImGuiKey_Minus) || pressed(ImGuiKey_KeypadSubtract))
        zoom.half_steps = std::max(zoom.minimum, zoom.half_steps - 1);
}

void WindowPointer::before_poll(ImGuiIO& io) {
    // GLFW also uses MousePos to suppress duplicates and to warp the cursor.
    if (!ImGui::IsMousePosValid(&io.MousePos)) return;
    if (io.WantSetMousePos) native = ImVec2(io.MousePos.x / units.x, io.MousePos.y / units.y);
    io.MousePos = native;
}

void WindowPointer::before_frame(ImGuiContext& ctx, ImVec2 next) {
    ImGuiIO& io = ctx.IO;
    const bool present = ImGui::IsMousePosValid(&io.MousePos);
    const bool known = ImGui::IsMousePosValid(&native);
    const ImVec2 logical = known ? ImVec2(native.x * next.x, native.y * next.y) : native;
    if (present) io.MousePos = logical;
    if (known && (units.x != next.x || units.y != next.y)) {
        // Keep the exact drag distance before this frame's events. Scaling
        // a rounded origin can move it even when the pointer stays still.
        const ImVec2 previous = ctx.MouseLastValidPos;
        ctx.MouseLastValidPos = ImFloor(logical);
        if (present) io.MousePosPrev = ctx.MouseLastValidPos;
        for (int b = 0; b < ImGuiMouseButton_COUNT; ++b) {
            ImVec2& origin = io.MouseClickedPos[b];
            if (!ImGui::IsMousePosValid(&origin)) continue;
            if (io.MouseDown[b]) {
                origin.x += ctx.MouseLastValidPos.x - previous.x;
                origin.y += ctx.MouseLastValidPos.y - previous.y;
            } else {
                origin = ImVec2(origin.x * (next.x / units.x), origin.y * (next.y / units.y));
            }
        }
    }
    units = next;
    next_event = ctx.InputEventsNextEventId;
    for (auto& event : ctx.InputEventsQueue) {
        if (event.Type != ImGuiInputEventType_MousePos) continue;
        auto& p = event.MousePos;
        if (p.PosX == -FLT_MAX || p.PosY == -FLT_MAX) continue;
        p.PosX *= units.x;
        p.PosY *= units.y;
    }
}

void WindowPointer::after_frame(ImGuiContext& ctx) {
    // AddMousePosEvent records whole window points. Restore any events
    // that ImGui deferred, before the next poll appends to the queue.
    auto point = [this](const ImGuiInputEventMousePos& p) {
        if (p.PosX == -FLT_MAX || p.PosY == -FLT_MAX) return ImVec2(p.PosX, p.PosY);
        return ImVec2(std::round(p.PosX / units.x), std::round(p.PosY / units.y));
    };
    for (int i = ctx.InputEventsTrail.Size - 1; i >= 0; --i) {
        const auto& event = ctx.InputEventsTrail[i];
        if (event.Type != ImGuiInputEventType_MousePos) continue;
        // Retain the last window point for a held press outside the window.
        if (ImGui::IsMousePosValid(&ctx.IO.MousePos)) native = point(event.MousePos);
        break;
    }
    for (auto& event : ctx.InputEventsQueue) {
        if (event.EventId == next_event) break;  // New events already use window points.
        if (event.Type != ImGuiInputEventType_MousePos) continue;
        const ImVec2 p = point(event.MousePos);
        event.MousePos.PosX = p.x;
        event.MousePos.PosY = p.y;
    }
}

CaliperApp::CaliperApp(std::vector<std::string> instrument_dirs, bool hidden)
    : instrument_dirs_(std::move(instrument_dirs)), hidden_(hidden) {}

bool CaliperApp::initialize() {
    // The hidden window takes the mechanism of the test binaries that open
    // hidden windows (tests/support/glfw_background.h): the background activation
    // policy before and after glfwInit(), and no menu bar from GLFW, so the
    // process has no Dock icon, takes no menu bar and is never activated.
    // The window is created invisible and unfocused (create_window_and_init)
    // and nothing shows it later; run() hides it again should anything do.
    if (hidden_) {
        caliper_host::use_background_activation_policy();
        glfwInitHint(GLFW_COCOA_MENUBAR, GLFW_FALSE);
    }
    if (!glfwInit()) {
        caliper_host::StderrLine() << "GLFW init failed";
        return false;
    }
    if (hidden_) caliper_host::use_background_activation_policy();

    // Renderer seam (docs/instruments/rendering.md): the choice of the
    // platform's renderer lives in libcaliper's core_lifecycle so every
    // embedder gets the same policy. The host owns the window and starts
    // the renderer below. There is no fallback renderer: where none is
    // chosen or it cannot start, the app refuses with one message.
    std::string refusal;
    renderer_ = caliper_host::core_select_renderer(&refusal);
    if (!renderer_) {
        caliper_host::StderrLine() << "caliper: " << refusal;
        glfwTerminate();
        return false;
    }

    // Display asleep / headless-ish states can return NULL here — fall
    // back to a sane default window instead of crashing at startup.
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    int ww = 1440, wh = 900;
    if (hidden_) {
        // The same size on every display, for reproducible captures.
        ww = 1280;
        wh = 800;
    } else if (monitor) {
        int ax, ay, aw, ah;
        glfwGetMonitorWorkarea(monitor, &ax, &ay, &aw, &ah);
        // GLFW work areas and window sizes are both in screen coordinates.
        // Dividing by Retina scale here made the window half-sized.
        ww = (int)(aw * 0.95f);
        wh = (int)(ah * 0.95f);
    }

    // Dev hook: CALIPER_WINDOW_SIZE=<W>x<H> (e.g. 1440x900, screen
    // coordinates) overrides the 95%-of-work-area size, so screenshots and
    // layout checks are reproducible on any display. Malformed values are
    // ignored and the default stands.
    if (const char* ws = std::getenv(caliper_env::kWindowSize)) {
        int w = 0, h = 0;
        char tail = 0;
        if (std::sscanf(ws, "%dx%d%c", &w, &h, &tail) == 2 &&
            w > 0 && h > 0 && w <= 16384 && h <= 16384) {
            ww = w;
            wh = h;
        }
    }

    // Instrument-canvas ImGui/ImPlot/ImPlot3D contexts + docking flag are
    // created by libcaliper (core_lifecycle) — they must exist before the
    // renderer wires its ImGui backend. Host chrome styling follows.
    caliper_host::core_create_ui_context();

    // imgui.ini lives in the app-data folder, not the working directory:
    // the landing panes and the instrument dock layout persist per user,
    // and a launch from Finder (cwd "/") or a build dir no longer drops
    // ini files around. IniFilename is a raw pointer read until shutdown,
    // so the path string is static.
    static const std::string ini = caliper::app_data_path("imgui.ini");
    // The hidden window reads and writes no layout: every run is a first
    // run's, and the user's saved layout is left alone.
    ImGui::GetIO().IniFilename = hidden_ ? nullptr : ini.c_str();

    // Sternbild house style. Faces first: apply_style() reads the UI font
    // size, and the first NewFrame() fixes style.FontSizeBase from the
    // default font. The 1.92 dynamic atlas takes fonts before the backend
    // exists, so this precedes renderer_->init().
    sternbild::load_fonts();
    sternbild::apply_style();

    // Both renderers refresh the GLFW metrics immediately before NewFrame.
    // Only the desktop context uses this transform. The hidden drivers
    // already supply positions from logical item rectangles.
    desktop_settings_.start(caliper::app_data_dir());
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_NewFramePre;
    hook.UserData = this;
    hook.Callback = [](ImGuiContext* ctx, ImGuiContextHook* hook) {
        auto& app = *static_cast<CaliperApp*>(hook->UserData);
        app.desktop_settings_.refresh();
        const ImVec2 units = app.desktop_settings_.zoom().apply(ctx->IO);
        if (!app.hidden_) app.pointer_.before_frame(*ctx, units);
    };
    ImGui::AddContextHook(ImGui::GetCurrentContext(), &hook);

    if (!create_window_and_init(ww, wh)) {
        caliper_host::StderrLine() << "caliper: "
                  << caliper_host::renderer_start_refusal(
                         renderer_->name(), window_ ? renderer_->start_error()
                                                    : std::string("GLFW could not create a window"));
        glfwTerminate();
        return false;
    }
    caliper_host::StderrLine() << "[renderer] " << renderer_->name();
    landing_.log("renderer", renderer_->name());
    if (hidden_) {
        int fw = 0, fh = 0;
        glfwGetFramebufferSize(window_, &fw, &fh);
        caliper_host::StderrLine() << "[hidden] the window is not shown (visible "
                  << glfwGetWindowAttrib(window_, GLFW_VISIBLE) << ", focused "
                  << glfwGetWindowAttrib(window_, GLFW_FOCUSED) << ", background policy "
                  << caliper_host::background_activation_policy_active() << ", framebuffer " << fw
                  << "x" << fh << ")";
    }
    caliper_host::services_init();
    // caliper.ui.v1_1 dock hints go to the instrument page's layout.
    caliper_host::set_dock_hint_sink(
        [](void* layout, const char* title, uint32_t role) {
            static_cast<caliper_host::DockLayout*>(layout)->hint(title, role);
        },
        &page_view_.dock_layout());
    // Hand the live renderer to the bridge (caliper.tensor_bridge.v1); it is
    // cleared before renderer teardown in cleanup(). Do this right after the
    // renderer is up so the first instrument frame can vend textures.
    caliper_host::services_set_renderer(renderer_.get());

    // Scan for instruments in the search order: the development folders
    // (--instruments, then CALIPER_INSTRUMENT_PATH), the workspace's
    // blueprint-based instruments, the user instruments folder, then the
    // instruments shipped next to the executable. Of several copies of
    // one id the loader keeps the highest version that passes. The
    // workspace's folder is only read, so a workspace that is not open
    // yet stays uncreated.
    scan_instruments();

    // Dev hook: CALIPER_AUTOLAUNCH=<manifest id> skips the landing page
    // and launches that instrument immediately — reproduces a row launch
    // for headless debugging/CI and seeds the future `caliper dev` workflow.
    if (const char* want_id = std::getenv(caliper_env::kAutolaunch)) {
        const int i = loader_->find(want_id);
        if (i >= 0) {
            caliper_host::StderrLine() << "[autolaunch] " << want_id;
            landing_.log("autolaunch", want_id);
            launch_instrument(i);
        }
    }

    // CALIPER_CHROMELESS=1, for recordings: the instrument page draws
    // neither its page bar nor its status bar, so the dock space and the
    // instrument's windows fill the whole window. Esc goes Home from
    // this mode. The landing and live pages keep their bars.
    if (const char* c = std::getenv(caliper_env::kChromeless))
        chromeless_ = std::strcmp(c, "1") == 0;

    // Dev hook: CALIPER_AUTOATTACH=<pid> attaches to that process's live
    // session as soon as the landing lists it (F4, then Enter on its row),
    // for screenshots and headless checks of the live page. Once: a
    // session that cannot attach is left alone.
    if (const char* aa = std::getenv(caliper_env::kAutoattach))
        autoattach_pid_ = std::atoi(aa);

    // Testing aid: CALIPER_TEST_UI=<script> plays scripted mouse and key
    // input into the live page (live/live_ui_driver.h), only while the
    // window is hidden, so a test clicks the real widgets and nothing
    // appears on the screen.
    if (const char* ui = std::getenv(caliper_env::kTestUi)) {
        if (hidden_ && *ui) {
            ui_driver_ = std::make_unique<caliper_live::UiDriver>(ui);
            give_ui_driver_blueprint_hooks();
        }
        else if (*ui) caliper_host::StderrLine() << "[ui] " << caliper_env::kTestUi << " needs --hidden; ignored";
    }
    // The same for the blueprint page (builder/blueprint_ui_driver.h), whose shots
    // go to CALIPER_TEST_BLUEPRINT_UI_SHOTS.
    if (const char* su = std::getenv(caliper_env::kTestBlueprintUi)) {
        const char* dir = std::getenv(caliper_env::kTestBlueprintUiShots);
        if (hidden_ && *su) blueprint_ui_ = std::make_unique<caliper_host::BlueprintUiDriver>(su, dir ? dir : ".");
        else if (*su) caliper_host::StderrLine() << "[ui] " << caliper_env::kTestBlueprintUi << " needs --hidden; ignored";
    }
    // CALIPER_FRAME_LOG=<file>: one line per frame of the visible or hidden app
    // (shell/frame_log.h, log_frame()), for a person who records a stall.
    if (const char* fl = std::getenv(caliper_env::kFrameLog); fl && *fl) {
        std::string header = kFrameLogHeader;
#if defined(__APPLE__) && CALIPER_WITH_BUILDER
        const char* shots = std::getenv(caliper_env::kTestBlueprintUiShots);
        if (blueprint_ui_ && blueprint_ui_->records_pen() && shots && *shots) {
            pen_dir_ = shots;
            header += "\tpen";
            // Avoid a framebuffer-only drawable at the first recorded frame.
            renderer_->trace_window_frame(0, {});
        }
#endif
        if (frame_log_.open(fl, header.c_str())) caliper_host::StderrLine() << "[frame log] " << fl;
        else caliper_host::StderrLine() << "[frame log] cannot open " << fl;
    }

    return true;
}

// --url: the stream to attach to once the app has started.
void CaliperApp::attach_at_start(const std::string& link) {
    caliper_host::StderrLine() << "[live] attaching to " << link.substr(0, link.find('?'));
    attach_stream(link);
}

// Creates the GLFW window with the renderer's hints and starts the
// renderer on it; false when either fails (window_ says which).
bool CaliperApp::create_window_and_init(int ww, int wh) {
    glfwDefaultWindowHints();
    renderer_->window_hints();
    if (hidden_) {
        // Never shown, never focused (GLFW shows and focuses a window at
        // creation only when it is visible).
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);
    }
    window_ = glfwCreateWindow(ww, wh, app_window_title().c_str(), nullptr, nullptr);
    if (!window_) return false;
    // Files dropped on the window (the Finder, a file manager) are
    // imported into the workspace by the blueprint page's builder.
    glfwSetWindowUserPointer(window_, this);
    glfwSetDropCallback(window_, [](GLFWwindow* w, int count, const char** paths) {
        auto* app = static_cast<CaliperApp*>(glfwGetWindowUserPointer(w));
        if (!app || count <= 0) return;
        std::vector<std::string> list;
        for (int i = 0; i < count && i < 256; ++i)
            if (paths[i] && *paths[i]) list.emplace_back(paths[i]);
        app->on_drop(std::move(list));
    });
    // The close button and ⌘Q: "Save changes to <name>?" first when the
    // open blueprint has unsaved changes (on_close_request).
    glfwSetWindowCloseCallback(window_, [](GLFWwindow* w) {
        if (auto* app = static_cast<CaliperApp*>(glfwGetWindowUserPointer(w))) app->on_close_request();
    });
    // A press at the pointer's place, on macOS only: GLFW's macOS backend gives a mouse press without the
    // place of its event (cocoa_window.m, mouseDown:), and the window gets no cursor moves
    // while it is not the key window or while moves do not reach it, so ImGui would put the
    // press at the last place it was given, often hundreds of points away, and the drag's
    // first move would then carry that whole distance in one frame. The pointer's place goes
    // to ImGui first: ImGui's GLFW backend (installed by the renderer below) calls the
    // callback it finds here before it adds the button.
#ifdef __APPLE__
    glfwSetMouseButtonCallback(window_, [](GLFWwindow* w, int, int action, int) {
        auto* app = static_cast<CaliperApp*>(glfwGetWindowUserPointer(w));
        if (action != GLFW_PRESS || !app || !ImGui::GetCurrentContext()) return;
        double x = 0.0, y = 0.0;
        if (app->press_at_valid_) {
            x = app->press_at_[0];
            y = app->press_at_[1];
        } else {
            glfwGetCursorPos(w, &x, &y);
        }
        ImGui::GetIO().AddMousePosEvent(float(x), float(y));
    });
#endif
    if (!renderer_->init(window_)) return false;
    caliper_host::mouse_latency_start(window_);
    return true;
}

#ifdef __APPLE__
bool CaliperApp::desktop_menu_enabled(caliper_host::DesktopMenu::Action action) {
    using Action = caliper_host::DesktopMenu::Action;
    if (glfwWindowShouldClose(window_)) return false;
    const auto zoom = desktop_settings_.zoom();
    if (action == Action::zoom_in) return zoom.half_steps < zoom.maximum;
    if (action == Action::zoom_out) return zoom.half_steps > zoom.minimum;
    if (action == Action::zoom_reset) return zoom.half_steps != zoom.default_steps;
    if (save_prompt_.waiting()) return false;

    const bool home = page_ == AppPage::Landing;
    const auto* text = ImGui::GetInputTextState(ImGui::GetActiveID());
    const bool history = action == Action::undo || action == Action::redo;
    if (popup_open_prev_) {
        if (!history || !text) return false;
        // Only the frontmost modal's active field can receive a menu chord.
        const ImGuiContext& ui = *ImGui::GetCurrentContext();
        ImGuiWindow* modal = ImGui::GetTopMostPopupModal();
        if (!modal || ui.OpenPopupStack.back().Window != modal || !ui.ActiveIdWindow ||
            !ImGui::IsWindowChildOf(ui.ActiveIdWindow, modal, false, false))
            return false;
    }
    if (action == Action::close) return true;
    if (history && text)
        return !(text->Flags & (ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_NoUndoRedo));

#if CALIPER_WITH_BUILDER
    if (save_prompt_.instruments.active()) return false;
    if (action == Action::settings)
        return agent_settings_.is_open() || !agent_settings_open();
    if (agent_settings_open()) return false;
    if (page_ == AppPage::Blueprint) {
        if (action == Action::command) return true;
        if (action == Action::find) {
            const auto widget = blueprint_page_->widget_state();
            return widget == "idle" || widget == "applied";
        }
        if (action == Action::save) {
            auto* builder = blueprint_page_->builder();
            const auto widget = blueprint_page_->widget_state();
            return builder && builder->build_mode() && builder->open_blueprint() &&
                (widget == "idle" || widget == "applied");
        }
        if (ImGui::GetIO().WantTextInput) return false;
        const int entry = blueprint_entry_.empty() ? -1 : loader_->find(blueprint_entry_);
        if (entry >= 0 && workspace_instrument_id(loader_->at(entry)).empty()) return false;
        if (action == Action::new_instrument) return true;
        if (history) {
            auto* builder = blueprint_page_->builder();
            const auto widget = blueprint_page_->widget_state();
            return builder && builder->open_blueprint() && (widget == "idle" || widget == "applied") &&
                (action == Action::undo ? builder->can_undo() : builder->can_redo());
        }
    }
#endif
    return home && (action == Action::open_project || action == Action::attach_session ||
                    action == Action::find || action == Action::command || (action == Action::live_page && live_.attached()));
}
#endif

void CaliperApp::request_window_close() {
    glfwSetWindowShouldClose(window_, GLFW_TRUE);
    on_close_request();
}

// The window's close request (its close button, ⌘W, ⌘Q, the input driver's
// `close`), which GLFW makes after it has set the close flag: with unsaved
// changes in the open blueprint it asks first, and the window closes after
// Save or Don't Save. While the session's worker runs a command the open
// blueprint cannot be read, so the close waits for the command, saying so with
// Cancel, and then asks if there is anything to save (save_prompt.h,
// hold_close). A hidden app's SIGTERM, CALIPER_EXIT_AFTER and the
// driver's `quit` set the flag without a request and never ask.
void CaliperApp::on_close_request() {
    if (quit_confirmed_) return;
    if (save_prompt_.hold_close(*session_, [this] {
            quit_confirmed_ = true;
            glfwSetWindowShouldClose(window_, GLFW_TRUE);
        }))
        glfwSetWindowShouldClose(window_, GLFW_FALSE);
}

void CaliperApp::cleanup() {
    // The side chat's agent first, while the API it calls still answers.
    // Then the API: calls still waiting for a frame get 503. Then the
    // builder session: its worker, its journal and its database close
    // here, before the host's own stores.
    chat_->shutdown();
#if CALIPER_WITH_BUILDER
    for (auto& [_, probe] : demo_feature_probes_) probe.shutdown();
    agent_settings_.shutdown();
#endif
    api_.stop();
    api_.set_command_gateway(nullptr);
    session_->set_panel_renderer(nullptr);
    providers_.close(*session_);   // before the session and the host's stores
#if CALIPER_WITH_BUILDER
    close_runner();   // every managed run's process ends here, by its process id
#endif
    approvals_->close();
    if (live_.core()) caliper_live_set_event_tap(live_.core(), {});
    session_->set_run_link(nullptr);   // before the attachment goes
#if CALIPER_WITH_BUILDER
    session_->set_program_host(nullptr);
    session_->set_draw_host(nullptr);
#endif
    session_->close();
    // Workers FIRST: a job may hold a pointer into instrument state, so
    // every worker must be joined before close_all() destroys that state
    // (the 139-at-exit was a worker touching a freed instrument
    // mid-teardown). Stores are still open here, so a finishing worker's
    // last metrics writes land safely.
    caliper_host::host_job_system().cancel_all_and_join();
    loader_->close_all();
    caliper_host::set_dock_hint_sink(nullptr, nullptr);
    // An attached session's views go while the bridge still has the
    // renderer; the loop ended after rendering the last frame that drew
    // them. Quitting while attached, on any page, is a detach.
    live_.detach();
    note_live_events();   // "detached"
    // Instruments are torn down first (they may release bridge textures
    // while the renderer is still live); THEN drop the renderer from the
    // bridge before renderer teardown, so no bridge thunk touches a
    // destroyed renderer.
    caliper_host::services_set_renderer(nullptr);
    // Close the DuckDB stores NOW — leaving them to static destructors
    // races DuckDB's globals and aborts in malloc at exit.
    caliper_host::services_shutdown();
    caliper_host::mouse_latency_stop();
    renderer_->shutdown();
    // The blueprint page's textures were the renderer's to destroy; their
    // records go while the UI context still exists.
    blueprint_page_->shutdown();
    caliper_host::core_destroy_ui_context();
    if (window_) glfwDestroyWindow(window_);
    glfwTerminate();
}
