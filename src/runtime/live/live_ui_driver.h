// live_ui_driver.h: a testing aid that plays a short script of mouse and key
// input into the current ImGui context, aimed at the run bar's widgets
// (live_controls.h, bar_widgets()) and at the live views' data areas
// (live_views_state.h, geo_area). A named press enters the control at draw
// time. Pointer and key input use ImGui's own event queue, so the
// widgets run their real click, drag and text-entry paths. The caliper_live
// tests drive the run bar with it; the app plays a script given in
// CALIPER_TEST_UI only when its window is hidden (--hidden), and never shows
// a window for it.
//
// The script is a list of steps separated by ';':
//   press <control>       activate the named control when drawn and enabled. The step waits while the
//                         app has open work, and stops the script when the app is at rest without
//                         that control (ControlPress::answer())
//   click <widget>        a click on "pause", "resume", "step", "action:<name>", "more"
//   set <param> <text>    ctrl+click the parameter's slider or field, type <text>, Enter
//   toggle <param>        a click on a boolean parameter's box
//   disabled <widget>     check an expected refusal on the drawn bar and log its reason
//   select <view>         a shift-drag across the top quarter of the view's image or plot area
//   pick <view> <fx> <fy> a click at the fraction (fx, fy) of the view's data area (a scene's pick)
//   hover <view> <fx> <fy> the pointer moves to that place, nothing pressed, and rests 10 frames
//   rect <view> <fx0> <fy0> <fx1> <fy1>
//                         a shift+alt drag between the two places: a rectangle selection
//   where <view>          logs the view's data area (x y w h in points), the framebuffer's
//                         pixels per point and the view's own geometry text (a scene's camera,
//                         and its scale bar's band as "scale_bar x0 y0 x1 y1" in points)
//   leave                 the pointer leaves the window (no hover is left behind)
//   wait <frames>         nothing for that many frames
//   state <run state>     wait until the run state is <run state> (paused, running, ...)
//   selected <space>      wait until the linked selection in <space> arrived with items (the echo of a
//                         select step), then 3 more frames, which print the page's log line for it
//   bar [<text>]          wait until the run state the bar wrote in the last frame starts
//                         with <text> (any text without one), and log it: bar shows '<text>'
// Four steps act on the blueprint page instead, through the hooks the app gives
// (set_blueprint_hooks()):
//   panel <id>            wait until the open blueprint's scene panel <id> draws its live scene
//   pick_panel <id> <fx> <fy>
//                         a pick at the fraction (fx, fy) of the scene panel's content
//                         (BlueprintPage::pick_scene), once the panel draws its live scene
//   held [<kind>]         wait until a call of events.wait waits on the event ring (a long
//                         poll), with a kind one whose filter takes events of that kind
//   drag_panel <id> <fx0> <fy0> <fx1> <fy1> <frames> [left|right|middle] [stale]
//                         once the panel draws its scene, a drag with that button (left without
//                         one) across its content from (fx0, fy0) to (fx1, fy1), fractions of it,
//                         one move each frame for <frames> frames; each frame logs the time since
//                         the frame before and what the panel drew: "drag <k> ms <time> <the probe
//                         of scene_probe>". With `stale`, as a window that got no cursor moves
//                         before the press: the pointer was last seen at (fx1, fy1), and the press
//                         at (fx0, fy0) comes through the platform's callback (platform_button)
// The app feeds the driver on the blueprint page only while the step is one of
// these, `press`, `wait` or `leave`.
// A step can wait for an agent, a script or another process. The driver logs each
// reason once per step. A missing argument or a refusal stops the script.
// A pointer action waits for an enabled control. The draw that takes the last
// input decides the result, because access can change after the pointer aims.
// A click, set or toggle aims again when its widget moves before the release.
//
// On the frame thread, call finish_draw() after the page and its overlays.
// Call feed() before the next ImGui::NewFrame().
#pragma once

#include "runtime/live/live_controls.h"
#include "runtime/live/live_views_state.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/script_step.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace caliper_live {

class UiDriver {
public:
    // What the steps on the blueprint page ask the app (src/app/application/frame_loop.cpp).
    struct BlueprintHooks {
        // Whether the open blueprint's scene panel `id` draws its live scene.
        std::function<bool(const std::string& id)> scene_ready;
        // Asks the scene panel `id` for a pick at (u, v) at its next draw;
        // false when it cannot take one.
        std::function<bool(const std::string& id, float u, float v)> scene_pick;
        // Whether a call of events.wait waits on the event ring; with a kind
        // ("pick"), one whose filter takes events of that kind ("" for any).
        // Nothing when no event has that kind, thus no call can ever wait for it.
        std::function<std::optional<bool>(const std::string& kind)> long_poll_held;
        // Where the scene panel `id` was drawn last (x, y, width, height in
        // points) and what it drew in words (BlueprintPage::scene_probe); false
        // before its first draw.
        std::function<bool(const std::string& id, float rect[4], std::string* probe)> scene_probe;
        // A press or a release as the platform delivers it, through the app's GLFW callbacks,
        // with (x, y) as the pointer's place: the `stale` drags' press.
        std::function<void(int button, bool down, float x, float y)> platform_button;
    };
    void set_blueprint_hooks(BlueprintHooks hooks) { blueprint_ = std::move(hooks); }
    // A press reads the controls of each page. The other steps need the live page or the blueprint page.
    bool press_step() const { return !done() && steps_[at_].verb == "press"; }
    // Whether the current step may run on the blueprint page.
    bool blueprint_step() const {
        if (done()) return false;
        const std::string& v = steps_[at_].verb;
        return v == "press" || v == "panel" || v == "pick_panel" || v == "held" || v == "drag_panel" || v == "wait" || v == "leave";
    }

    explicit UiDriver(const std::string& script) {
        std::stringstream all(script);
        std::string part;
        while (std::getline(all, part, ';')) {
            std::stringstream words(part);
            Step s;
            words >> s.verb >> s.a;
            std::getline(words, s.b);
            while (!s.b.empty() && s.b.front() == ' ') s.b.erase(s.b.begin());
            if (!s.verb.empty()) steps_.push_back(s);
        }
    }

    bool done() const { return at_ >= steps_.size() || !error_.empty(); }
    const std::string& error() const { return error_; }
    // What the driver did, one line per step, oldest first. Cleared by the call.
    std::vector<std::string> take_log() {
        std::vector<std::string> out;
        out.swap(log_);
        return out;
    }

    // The next poll can replace both the controls and the views. Keep
    // only the answer and geometry that the current step needs. `page` names
    // the page of this draw, and `work` is the open work of the app after it.
    void finish_draw(CaliperCore* core, const RunControls* rc, const std::string& page,
                     const std::vector<caliper_ui::OpenWork>& work) {
        if (done()) return;
        const Step& s = steps_[at_];
        draw_ = {};
        // A run state or a refusal has no answer until the bar has controls.
        if ((s.verb == "disabled" || s.verb == "state") && (!rc || !rc->have())) return;
        draw_.complete = true;
        draw_.refused = rc && rc->have() && !rc->access().allowed;
        if (s.verb == "press") {
            draw_.press = press_.answer(page, work);
            return;
        }
        if (s.verb == "state") {
            draw_.ready = rc && rc->have() && rc->state().run_state == s.a;
        } else if (s.verb == "selected" && rc) {
            for (const auto& sel : rc->selections())
                if (sel.space == s.a && !sel.items.empty()) draw_.ready = true;
        } else if (s.verb == "panel" || s.verb == "pick_panel") {
            draw_.ready = blueprint_.scene_ready && blueprint_.scene_ready(s.a);
        } else if (s.verb == "held") {
            const auto held = blueprint_.long_poll_held ? blueprint_.long_poll_held(s.a) : std::nullopt;
            draw_.ready = held.value_or(false);
            draw_.no_such_kind = !held;
        } else if (s.verb == "drag_panel") {
            draw_.ready = blueprint_.scene_probe && blueprint_.scene_probe(s.a, draw_.area, &draw_.text);
        } else if (phase_ == 0 && (s.verb == "where" || s.verb == "select" || s.verb == "pick" ||
                                   s.verb == "hover" || s.verb == "rect")) {
            const auto name = s.verb == "where" || s.verb == "select" ? s.name() : s.a;
            const auto* v = core ? caliper_live_views::find(core, name.c_str()) : nullptr;
            if (!v || !v->geo_valid) return;
            draw_.ready = s.verb == "where" ? v->updates != 0 : v->geo_area[2] >= 8.0f && v->geo_area[3] >= 8.0f;
            std::copy_n(v->geo_area, 4, draw_.area);
            if (s.verb == "where") {
                draw_.scale = ImGui::GetIO().DisplayFramebufferScale.x;
                draw_.text = v->geo_text;
            } else if (s.verb == "select" && (v->kind == CALIPER_LIVE_KIND_HEATMAP || v->kind == CALIPER_LIVE_KIND_IMAGE)) {
                std::copy_n(v->geo_window, 4, draw_.window);
                draw_.width = v->zoom_w;
                draw_.height = v->zoom_h;
            }
        }
    }

    void feed() {
        if (done()) return;
        const Step& s = steps_[at_];
        if (s.verb == "press") {
            if (s.a.empty()) return fail("press needs a control name");
            if (std::exchange(draw_.complete, false)) {
                if (draw_.press.pressed) return next("pressed " + s.name());
                if (!draw_.press.log.empty()) log_.push_back(draw_.press.log);
                if (!draw_.press.error.empty()) return fail(draw_.press.error);
            }
            press_.offer(s.name());
            return;
        }
        if (const std::string error = step_error(s); !error.empty()) return fail(error);
        if (!std::exchange(draw_.complete, false)) return;
        ImGuiIO& io = ImGui::GetIO();
        ++frames_;
        if (s.verb == "wait") {
            if (frames_ >= std::atoi(s.a.c_str())) next("waited " + s.a + " frames");
            return;
        }
        if (s.verb == "panel" || s.verb == "pick_panel") {
            float u = 0.5f, v = 0.5f;
            if (s.verb == "pick_panel" && std::sscanf(s.b.c_str(), "%f %f", &u, &v) != 2)
                return fail("pick_panel takes <id> <fx> <fy>");
            if (!draw_.ready) return waits("the scene panel '" + s.a + "' does not draw its scene");
            if (s.verb == "panel") return next("panel " + s.a + " draws its scene");
            if (!blueprint_.scene_pick || !blueprint_.scene_pick(s.a, u, v))
                return waits("the scene panel '" + s.a + "' takes no pick");
            next("pick_panel " + s.a + " " + s.b);
            return;
        }
        if (s.verb == "drag_panel") {
            drag_panel(io, s);
            return;
        }
        if (s.verb == "held") {
            if (draw_.no_such_kind) return fail("no event has the kind " + s.a);
            if (!draw_.ready) return waits("no call of events.wait is held");
            next("events.wait is held" + (s.a.empty() ? std::string() : " for " + s.a));
            return;
        }
        if (s.verb == "leave") {
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            next("left the window");
            return;
        }
        if (s.verb == "state") {
            if (!draw_.ready) return waits("the run has a different state");
            next("run state " + s.a);
            return;
        }
        if (s.verb == "selected") {
            if (phase_ == 0 && !draw_.ready) return waits("no selection arrived");
            // phase_ counts the frames since the selection arrived: the controls log its line in the frame
            // that takes it, and the app prints that log, thus the step ends 3 frames later.
            if (++phase_ > 3) next("selection in " + s.a + " arrived");
            return;
        }
        if (s.verb == "bar") {
            const std::string want = s.name();
            const std::string& shown = bar_state_text();
            if (shown.empty() || shown.compare(0, want.size(), want) != 0) return waits("the bar does not show this text");
            next("bar shows '" + shown + "'");
            return;
        }
        if (s.verb == "disabled") {
            const std::string held = held_back(s.name());
            const bool drawn = bar_widgets().count(s.name()) != 0;
            if (drawn && !held.empty()) next(held);
            else fail(drawn ? "'" + s.name() + "' is enabled" : held);
            return;
        }
        if (s.verb == "click" || s.verb == "toggle" || s.verb == "set") {
            // A widget's name may hold spaces (a view's): click takes the rest of the step.
            const std::string name = s.verb == "click" ? s.name() : "param:" + s.a;
            const std::string held = held_back(name);
            // A reply of the script can move the widget after the pointer aims at it, and then the click does
            // nothing. Thus the draws that take the press and the release must have the widget under the pointer.
            if (phase_ > 0 && phase_ <= 4 && moved(name)) {
                if (phase_ == 3) {   // the press went beside the widget: let go outside the window
                    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                    io.AddMouseButtonEvent(0, false);
                }
                phase_ = 0;
                return waits("'" + name + "' moved");
            }
            if (phase_ == 0) {
                const auto it = bar_widgets().find(name);
                if (it == bar_widgets().end()) return waits(held);
                if (!held.empty()) {
                    if (draw_.refused) return fail(held);
                    return waits(held);
                }
                // A box is clicked at its left edge (a checkbox's square).
                x_ = s.verb == "toggle" ? it->second.x0 + 6.0f : 0.5f * (it->second.x0 + it->second.x1);
                y_ = 0.5f * (it->second.y0 + it->second.y1);
                io.AddMousePosEvent(x_, y_);
                phase_ = 1;
                return;
            }
            // ImGui's "ctrl" (io.KeyCtrl) is Cmd on macOS: the event a backend
            // sends for Cmd is ImGuiMod_Super, which ImGui swaps (a physical
            // Ctrl+click would be a right click there).
            const ImGuiKey ctrl = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
            const bool typed = s.verb == "set";
            switch (phase_++) {
                case 1:
                    if (typed) io.AddKeyEvent(ctrl, true);
                    break;
                case 2: io.AddMouseButtonEvent(0, true); break;
                case 3: io.AddMouseButtonEvent(0, false); break;
                case 4:
                    if (!typed) end_input(held, s.verb + " " + s.a + " at " + where());
                    else io.AddKeyEvent(ctrl, false);
                    break;
                // The slider's text field opens with its text selected, so typing replaces it.
                case 5: io.AddInputCharactersUTF8(s.b.c_str()); break;
                case 6: io.AddKeyEvent(ImGuiKey_Enter, true); break;
                case 7:
                    io.AddKeyEvent(ImGuiKey_Enter, false);
                    end_input(held, "set " + s.a + " to " + s.b + " at " + where());
                    break;
            }
            return;
        }
        if (s.verb == "where") {
            const std::string view = s.name();
            if (!draw_.ready) return waits("the view is not drawn");
            char buf[160];
            std::snprintf(buf, sizeof buf, "where %s area %.2f %.2f %.2f %.2f scale %.3f", view.c_str(), draw_.area[0],
                          draw_.area[1], draw_.area[2], draw_.area[3], draw_.scale);
            next(std::string(buf) + (draw_.text.empty() ? "" : " " + draw_.text));
            return;
        }
        if (s.verb == "select") {
            constexpr int kMoves = 8;
            if (phase_ == 0) {
                if (!draw_.ready) return waits("the view is not drawn");
                ax_ = draw_.area[0];
                ay_ = draw_.area[1];
                aw_ = draw_.area[2];
                ah_ = draw_.area[3];
                // A heatmap or an image: its image, which may sit inside the
                // area with margins (cells keep their aspect).
                const double* gw = draw_.window;
                if (draw_.width > 0 && draw_.height > 0 && gw[1] > gw[0] && gw[3] > gw[2]) {
                    auto sx = [&](double c) { return ax_ + (float)((c - gw[0]) / (gw[1] - gw[0])) * aw_; };
                    auto sy = [&](double r) { return ay_ + (float)((r - gw[2]) / (gw[3] - gw[2])) * ah_; };
                    const float x0 = std::max(ax_, sx(0.0)), x1 = std::min(ax_ + aw_, sx((double)draw_.width));
                    const float y0 = std::max(ay_, sy(0.0)), y1 = std::min(ay_ + ah_, sy((double)draw_.height));
                    if (x1 - x0 >= 8.0f && y1 - y0 >= 8.0f) {
                        ax_ = x0;
                        ay_ = y0;
                        aw_ = x1 - x0;
                        ah_ = y1 - y0;
                    }
                }
                x_ = ax_ + 0.02f * aw_;
                y_ = ay_ + 0.02f * ah_;
                io.AddMousePosEvent(x_, y_);
                phase_ = 1;
                return;
            }
            if (phase_ == 1) {
                io.AddKeyEvent(ImGuiMod_Shift, true);
            } else if (phase_ == 2) {
                io.AddMouseButtonEvent(0, true);
            } else if (phase_ < 3 + kMoves) {
                const float t = (float)(phase_ - 2) / (float)kMoves;
                io.AddMousePosEvent(ax_ + (0.02f + 0.96f * t) * aw_, ay_ + (0.02f + 0.23f * t) * ah_);
            } else if (phase_ == 3 + kMoves) {
                io.AddMouseButtonEvent(0, false);
            } else {
                io.AddKeyEvent(ImGuiMod_Shift, false);
                next("select in " + s.name());
                return;
            }
            ++phase_;
            return;
        }
        if (s.verb == "pick" || s.verb == "hover" || s.verb == "rect") {
            // The view's name is one word here; the fractions follow it.
            if (phase_ == 0) {
                if (!draw_.ready) return waits("the view is not drawn");
                std::stringstream fr(s.b);
                float f[4] = {0.5f, 0.5f, 0.5f, 0.5f};
                for (float& x : f) fr >> x;
                ax_ = draw_.area[0] + f[0] * draw_.area[2];
                ay_ = draw_.area[1] + f[1] * draw_.area[3];
                aw_ = draw_.area[0] + f[2] * draw_.area[2];   // rect: the far corner
                ah_ = draw_.area[1] + f[3] * draw_.area[3];
                x_ = ax_;
                y_ = ay_;
                io.AddMousePosEvent(x_, y_);
                phase_ = 1;
                return;
            }
            if (s.verb == "hover") {
                if (++phase_ > 10) next("hover in " + s.a + " at " + where());
                return;
            }
            if (s.verb == "pick") {
                switch (phase_++) {
                    case 1: io.AddMouseButtonEvent(0, true); break;
                    case 2: io.AddMouseButtonEvent(0, false); break;
                    default:
                        if (phase_ > 8) next("pick in " + s.a + " at " + where());   // its readback lands
                        break;
                }
                return;
            }
            constexpr int kMoves = 8;   // rect
            if (phase_ == 1) {
                io.AddKeyEvent(ImGuiMod_Shift, true);
                io.AddKeyEvent(ImGuiMod_Alt, true);
            } else if (phase_ == 2) {
                io.AddMouseButtonEvent(0, true);
            } else if (phase_ < 3 + kMoves) {
                const float t = (float)(phase_ - 2) / (float)kMoves;
                io.AddMousePosEvent(ax_ + (aw_ - ax_) * t, ay_ + (ah_ - ay_) * t);
            } else if (phase_ == 3 + kMoves) {
                io.AddMouseButtonEvent(0, false);
            } else {
                io.AddKeyEvent(ImGuiMod_Alt, false);
                io.AddKeyEvent(ImGuiMod_Shift, false);
                next("rect in " + s.a);
                return;
            }
            ++phase_;
            return;
        }
        fail("unknown step '" + s.verb + "'");
    }

private:
    struct Step {
        std::string verb, a, b;
        std::string name() const { return a + (b.empty() ? "" : " " + b); }
    };

    // What stops a step before it waits: a missing word, or an app without the blueprint page.
    std::string step_error(const Step& s) const {
        static const caliper_ui::StepWords words = {
            {"click", "<widget>"}, {"disabled", "<widget>"}, {"drag_panel", "<id>"}, {"hover", "<view>"},
            {"panel", "<id>"}, {"pick", "<view>"},
            {"pick_panel", "<id> <fx> <fy>"}, {"rect", "<view>"}, {"select", "<view>"}, {"selected", "<space>"},
            {"set", "<param> <text>"}, {"state", "<run-state>"}, {"toggle", "<param>"}, {"wait", "<frames>"},
            {"where", "<view>"}};
        const bool scene = s.verb == "panel" || s.verb == "pick_panel" || s.verb == "drag_panel";
        if ((scene && !blueprint_.scene_ready) || (s.verb == "held" && !blueprint_.long_poll_held))
            return s.verb + ": the app has no blueprint page";
        return caliper_ui::step_error(words, s.verb, s.name());
    }

    // A drag across a scene panel of the blueprint page: phase 0 places the pointer, 1 presses,
    // 2 .. moves + 1 move it one step each frame, then the release and one frame after it. Each
    // frame from the press on logs the probe, which tells what the frame before drew.
    void drag_panel(ImGuiIO& io, const Step& s) {
        const auto& rect = draw_.area;
        const bool ready = draw_.ready;
        if (phase_ == 0) {
            float f[5] = {0, 0, 0, 0, 0};
            char which[16] = "left", how[16] = "";
            const int n =
                std::sscanf(s.b.c_str(), "%f %f %f %f %f %15s %15s", &f[0], &f[1], &f[2], &f[3], &f[4], which, how);
            if (std::strcmp(which, "stale") == 0) {   // the button left out
                std::strcpy(how, "stale");
                std::strcpy(which, "left");
            }
            button_ = std::strcmp(which, "right") == 0 ? 1 : std::strcmp(which, "middle") == 0 ? 2 : 0;
            stale_ = std::strcmp(how, "stale") == 0;
            if (n < 5 || f[4] < 1 || (button_ == 0 && std::strcmp(which, "left") != 0) ||
                (*how && !stale_) || (stale_ && !blueprint_.platform_button)) {
                fail("drag_panel needs <id> <fx0> <fy0> <fx1> <fy1> <frames> [left|right|middle] [stale]");
                return;
            }
            if (!ready || rect[2] < 8.0f || rect[3] < 8.0f)
                return waits("the scene panel '" + s.a + "' does not draw its scene");
            ax_ = rect[0] + f[0] * rect[2];
            ay_ = rect[1] + f[1] * rect[3];
            aw_ = rect[0] + f[2] * rect[2];   // the end of the drag
            ah_ = rect[1] + f[3] * rect[3];
            moves_ = int(f[4]);
            x_ = ax_;
            y_ = ay_;
            // A stale drag: the pointer was last seen at the drag's end, far from its press.
            if (stale_) io.AddMousePosEvent(aw_, ah_);
            else io.AddMousePosEvent(x_, y_);
            phase_ = 1;
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (phase_ > 1) {
            char head[64];
            std::snprintf(head, sizeof head, "drag %d ms %.3f ", phase_ - 1,
                          std::chrono::duration<double, std::milli>(now - last_).count());
            log_.push_back(head + (ready ? draw_.text : std::string("no probe")));
        }
        last_ = now;
        if (phase_ == 1) {
            if (stale_) blueprint_.platform_button(button_, true, x_, y_);
            else io.AddMouseButtonEvent(button_, true);
        } else if (phase_ < 2 + moves_) {
            const float t = float(phase_ - 1) / float(moves_);
            x_ = ax_ + (aw_ - ax_) * t;
            y_ = ay_ + (ah_ - ay_) * t;
            io.AddMousePosEvent(x_, y_);
        } else if (phase_ == 2 + moves_) {
            io.AddMouseButtonEvent(button_, false);
        } else {
            next("drag_panel " + s.a + " " + s.b);
            return;
        }
        ++phase_;
    }

    // Why the bar's widget takes no input in the last draw, "" when it does.
    static std::string held_back(const std::string& name) {
        const auto it = bar_widgets().find(name);
        if (it == bar_widgets().end()) return "'" + name + "' is not drawn";
        return it->second.why_not.empty() ? "" : "'" + name + "' is disabled: " + it->second.why_not;
    }
    // Whether the last draw has the bar's widget at a different place than the pointer.
    bool moved(const std::string& name) const {
        const auto it = bar_widgets().find(name);
        if (it == bar_widgets().end()) return false;
        const WidgetRect& at = it->second;
        return x_ < at.x0 || x_ >= at.x1 || y_ < at.y0 || y_ >= at.y1;
    }
    // The widget can change after the pointer aims at it. Thus the draw that took the last input decides the step.
    void end_input(const std::string& held, const std::string& line) {
        if (held.empty()) next(line);
        else fail(held);
    }

    std::string where() const {
        char buf[48];
        std::snprintf(buf, sizeof buf, "(%.0f, %.0f)", x_, y_);
        return buf;
    }
    void next(const std::string& line) {
        log_.push_back(line);
        ++at_;
        phase_ = 0;
        frames_ = 0;
        said_.clear();
    }
    void waits(const std::string& why) {
        const Step& s = steps_[at_];
        if (said_.insert(why).second) log_.push_back("waits: " + s.verb + (s.a.empty() ? "" : " " + s.name()) + ": " + why);
    }
    void fail(const std::string& why) {
        error_ = why;
        log_.push_back("stopped: " + why);
    }

    struct Draw {
        bool complete = false, ready = false, no_such_kind = false, refused = false;
        caliper_ui::ControlPress::Answer press;
        float area[4]{}, scale = 0;
        double window[4]{};
        int width = 0, height = 0;
        std::string text;
    } draw_;

    std::vector<Step> steps_;
    size_t at_ = 0;
    int phase_ = 0, frames_ = 0, moves_ = 0, button_ = 0;
    bool stale_ = false;
    std::chrono::steady_clock::time_point last_{};
    float x_ = 0, y_ = 0, ax_ = 0, ay_ = 0, aw_ = 0, ah_ = 0;
    std::string error_;
    std::vector<std::string> log_;
    std::set<std::string> said_;   // what the current step already said that it waits for
    BlueprintHooks blueprint_;
    caliper_ui::ControlPress press_;
};

}  // namespace caliper_live
