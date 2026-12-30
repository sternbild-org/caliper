// Use the current session for the preview only when the host has no run.
#include "app/pages/landing_run_preview.h"

#include "app/pages/landing_controls.h"
#include "app/platform/shortcuts.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>

#include <cmath>
#include <cstdio>
#include <optional>
#include <string>

namespace {

using namespace landing_controls;
namespace col = sternbild::col;
namespace font_size = sternbild::font_size;
namespace metric = sternbild::metric;
using caliper_host::shortcuts::kLivePageKey;

}  // namespace

void draw_landing_run_preview(const LandingScreen::Context& ctx, const LandingScreen::LiveSession* live,
                              LandingNavigation& navigation, LandingObservations& observations) {
    using RunPreview = LandingScreen::RunPreview;
    RunPreview fallback;
    if (!ctx.run_preview && live) {
        if (live->script != live->session) fallback.script = live->script;
        fallback.state = live->lost ? "lost" : live->ended ? "ended" : "attached";
    }
    const RunPreview& run = ctx.run_preview ? *ctx.run_preview : fallback;
    const bool active = run.state == "starting" || run.state == "running" || run.state == "pausing" ||
                        run.state == "paused" || run.state == "stepping" || run.state == "connected" ||
                        run.state == "attached";
    section_heading(active && !run.detached ? "Current Run" : "Recent Run", nullptr);
    ImFont* ui = sternbild::fonts().ui;
    std::string name = run.workspace;
    if (!run.script.empty() && run.script != run.workspace) {
        if (!name.empty()) name += " / ";
        name += run.script;
    }
    if (run.detached) name += " (" + run.id + ")";
    if (!name.empty()) cell_wrapped(name.c_str(), ui, font_size::ui, col::parchment);
    if (!run.state.empty()) {
        const std::string status = title_case_word(run.state) + (run.detached ? " (detached)" : "");
        cell_wrapped(status.c_str(), ui, font_size::ui, active ? col::live_mark : col::secondary);
    }
    if (run.step) {
        const std::string step = "Checkpoint " + std::to_string(*run.step);
        cell_wrapped(step.c_str(), ui, font_size::ui, col::primary_action);
    }
    auto sample = [&](const std::optional<RunPreview::Sample>& point, const char* format, double unit) {
        if (!point || !std::isfinite(point->value)) return;
        char text[88];
        std::snprintf(text, sizeof text, format, point->value * unit);
        std::string label(text);
        if (point->step && point->step != run.step) label += " at step " + std::to_string(*point->step);
        cell_wrapped(label.c_str(), ui, font_size::ui, col::primary_action);
    };
    sample(run.accuracy, "Batch accuracy %.1f%%", 100.0);
    sample(run.loss, "Batch loss %.4g", 1.0);

    if (ctx.connect_run || ctx.reopen_run_workspace) {
        if (!run.instrument.empty()) cell_wrapped(run.instrument.c_str(), ui, font_size::ui, col::parchment);
        const char* label = run.instrument.empty() ? "Reopen Workspace" : "Reopen Instrument";
        if (ctx.connect_run) label = "Connect to Run";
        ImGui::PushID(run.id.c_str());
        if (caliper_ui::pressed(ctx.connect_run ? "home:connect-run" : "home:reopen-run", sternbild::key_button("", label))) {
            navigation.request_run();
            navigation.clear_enter();
        }
        remember_item(observations, ctx.connect_run ? "home:connect-run" : "home:reopen-run");
        ImGui::PopID();
    } else if (live) {
        if (caliper_ui::pressed("home:live-page", sternbild::key_button(kLivePageKey, "Live Page"))) {
            navigation.request_live();
            navigation.clear_enter();
        }
        remember_item(observations, "home:live-page");
    }
    ImGui::Dummy(ImVec2(0.0f, metric::pad));
}
