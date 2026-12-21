// Prepare the desktop and its initial state.
// CaliperApp owns the state. The frame thread handles errors within the app.
#include "app/application/application.h"
#include "app/builder/blueprint_ui_driver.h"
#include "app/platform/background_process.h"
#include "app/shell/stderr_line.h"
#include "protocol/base/app_paths.h"
#include "protocol/env_gen.h"
#include "runtime/embed/core_lifecycle.h"
#include "runtime/instrument_host/host_services.h"
#include "runtime/live/live_ui_driver.h"
#include "runtime/ui/dock_layout.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"
#include <GLFW/glfw3.h>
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
