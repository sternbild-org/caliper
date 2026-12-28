#include "runtime/ui/run_heartbeat.h"

#include "runtime/ui/bar_item_draw.h"
#include "runtime/ui/control_press.h"
#include "runtime/ui/sternbild_fonts.h"
#include "runtime/ui/sternbild_theme.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string_view>

namespace caliper_alive {

namespace {

constexpr const char* kDotSep = " \xC2\xB7 ";

std::string trim_copy(std::string_view raw) {
    std::size_t start = 0;
    std::size_t end = raw.size();
    while (start < end && std::isspace(static_cast<unsigned char>(raw[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
    return std::string(raw.substr(start, end - start));
}

std::string normalize_raw_state(std::string_view raw) {
    const std::string trimmed = trim_copy(raw);
    std::string lower;
    lower.reserve(trimmed.size());
    for (char ch : trimmed) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    if (lower.empty()) return "none";
    return lower;
}

bool is_active_running_state(std::string_view state) {
    return state == "running" || state == "stepping";
}

std::string normalize_display_state(std::string_view raw_state, bool attached, bool producer_alive) {
    if (raw_state == "starting") return "starting";
    if (!attached) return "idle";
    if (!producer_alive) {
        if (raw_state == "finished") return "finished";
        if (raw_state == "lost") return "lost";
        return "disconnected";
    }
    if (raw_state == "running") return "running";
    if (raw_state == "pausing") return "pausing";
    if (raw_state == "paused") return "paused";
    if (raw_state == "stepping") return "stepping";
    if (raw_state == "finished") return "finished";
    return "idle";
}

std::string format_rate(double steps_per_sec) {
    char buf[64];
    if (steps_per_sec < 0.1) {
        std::snprintf(buf, sizeof(buf), "%.2f", steps_per_sec);
    } else if (steps_per_sec < 1000.0) {
        std::snprintf(buf, sizeof(buf), "%.1f", steps_per_sec);
    } else {
        std::snprintf(buf, sizeof(buf), "%.0f", steps_per_sec);
    }
    return buf;
}

std::string format_summary(const HeartbeatSnapshot& snap, std::string_view launch_stage) {
    if (snap.run_state == "starting") {
        if (launch_stage.empty() || normalize_raw_state(launch_stage) == "starting") {
            return "starting";
        }
        return std::string("starting") + kDotSep + std::string(launch_stage);
    }

    std::string out = snap.run_state;
    if (snap.has_step) {
        out += kDotSep;
        out += "step ";
        out += std::to_string(snap.step);
    }
    if (snap.rate) {
        out += kDotSep;
        out += format_rate(*snap.rate);
        out += " steps/s";
    }
    return out;
}

std::int64_t saturating_add_ns(std::int64_t base, std::int64_t delta) {
    if (delta <= 0) return base;
    if (base > std::numeric_limits<std::int64_t>::max() - delta) {
        return std::numeric_limits<std::int64_t>::max();
    }
    return base + delta;
}

}  // namespace

HeartbeatSnapshot HeartbeatTracker::update(const HeartbeatInput& input) {
    const std::string raw = normalize_raw_state(input.run_state);
    const bool active_running_step =
        input.attached && input.producer_alive && is_active_running_state(raw) && input.has_step;
    const bool in_launch =
        (raw == "starting") || (input.launch_active && !active_running_step);

    attached_ = input.attached;
    producer_alive_ = input.producer_alive;
    raw_state_ = raw;
    rate_ = input.rate;

    if (in_launch) {
        display_state_ = "starting";
        launch_stage_ = trim_copy(input.launch_stage);
        has_last_step_ = false;
        last_step_ = 0;
        pulse_active_ = false;
        last_pulse_ns_ = 0;
        has_break_ = false;
        break_until_ns_ = 0;
        return snapshot(input.now_ns);
    }

    launch_stage_.clear();
    const bool active_stepping = input.attached && input.producer_alive && is_active_running_state(raw);
    display_state_ = normalize_display_state(raw, input.attached, input.producer_alive);

    if (!input.attached) {
        has_last_step_ = false;
        last_step_ = 0;
        pulse_active_ = false;
        last_pulse_ns_ = 0;
        has_break_ = false;
        break_until_ns_ = 0;
        return snapshot(input.now_ns);
    }

    if (!active_stepping) {
        pulse_active_ = false;
        last_pulse_ns_ = 0;
        has_break_ = false;
        break_until_ns_ = 0;
    }

    if (!input.has_step) {
        has_last_step_ = false;
        last_step_ = 0;
        pulse_active_ = false;
        last_pulse_ns_ = 0;
        has_break_ = false;
        break_until_ns_ = 0;
        return snapshot(input.now_ns);
    }

    const bool first_step = !has_last_step_;
    const bool step_changed = first_step || input.step != last_step_;
    if (step_changed) {
        has_last_step_ = true;
        last_step_ = input.step;

        if (active_stepping) {
            // Pure Data (Pd) [bng] flash/break rule (250 ms hold, 50 ms break):
            // 1. Inside a 50 ms dark break: keep dark until break ends.
            // 2. Inside an active flash (< 250 ms):
            //    - < 50 ms elapsed: keep current flash alive across frames.
            //    - >= 50 ms elapsed: break the flash and enforce a 50 ms dark gap.
            // 3. Otherwise: start a new flash at now_ns.
            if (has_break_ && input.now_ns < break_until_ns_) {
                pulse_active_ = false;
            } else {
                has_break_ = false;
                if (pulse_active_ && input.now_ns >= last_pulse_ns_) {
                    const std::uint64_t elapsed_ns =
                        static_cast<std::uint64_t>(input.now_ns) -
                        static_cast<std::uint64_t>(last_pulse_ns_);
                    if (elapsed_ns < static_cast<std::uint64_t>(kStepPulseHoldNs)) {
                        if (elapsed_ns < static_cast<std::uint64_t>(kStepPulseBreakNs)) {
                            // Keep current flash visible for at least 50 ms.
                        } else {
                            // Break active flash into a 50 ms dark gap so fast step rates
                            // visibly re-pulse on real step arrivals.
                            pulse_active_ = false;
                            has_break_ = true;
                            break_until_ns_ = saturating_add_ns(input.now_ns, kStepPulseBreakNs);
                        }
                    } else {
                        pulse_active_ = true;
                        last_pulse_ns_ = input.now_ns;
                    }
                } else {
                    pulse_active_ = true;
                    last_pulse_ns_ = input.now_ns;
                }
            }
        }
    }

    return snapshot(input.now_ns);
}

HeartbeatSnapshot HeartbeatTracker::snapshot(std::int64_t now_ns) const {
    HeartbeatSnapshot snap;
    snap.run_state = display_state_;
    snap.has_step = (display_state_ != "starting") && attached_ && has_last_step_;
    snap.step = snap.has_step ? last_step_ : 0;
    snap.pulse = pulse_intensity(now_ns);

    if (attached_ && producer_alive_ && is_active_running_state(display_state_)) snap.rate = rate_;
    snap.summary_text = format_summary(snap, launch_stage_);
    return snap;
}

float HeartbeatTracker::pulse_intensity(std::int64_t now_ns) const {
    if (!attached_ || !producer_alive_ || !is_active_running_state(display_state_)) {
        return 0.0f;
    }
    if (!pulse_active_) {
        return 0.0f;
    }
    if (has_break_ && now_ns < break_until_ns_) {
        return 0.0f;
    }
    if (now_ns <= last_pulse_ns_) {
        return 1.0f;
    }
    const std::uint64_t elapsed_ns =
        static_cast<std::uint64_t>(now_ns) - static_cast<std::uint64_t>(last_pulse_ns_);
    if (elapsed_ns >= static_cast<std::uint64_t>(kStepPulseHoldNs)) {
        return 0.0f;
    }
    const float progress = static_cast<float>(elapsed_ns) / static_cast<float>(kStepPulseHoldNs);
    return std::clamp(1.0f - progress, 0.0f, 1.0f);
}

void HeartbeatTracker::reset() {
    attached_ = false;
    producer_alive_ = false;
    raw_state_ = "none";
    display_state_ = "idle";
    launch_stage_.clear();
    has_last_step_ = false;
    last_step_ = 0;
    rate_.reset();
    pulse_active_ = false;
    last_pulse_ns_ = 0;
    has_break_ = false;
    break_until_ns_ = 0;
}

namespace {

// The text of the run in the status bar and its sizes with the mark before it.
struct HeartbeatSizes {
    std::string text;
    MeasuredText measured;
    float pad_x, half, outer_half, mark_box, gap, width;

    explicit HeartbeatSizes(const HeartbeatSnapshot& snap) {
        const float scale = sternbild::ui_scale();
        text = !snap.summary_text.empty() ? snap.summary_text : snap.run_state.empty() ? "idle" : snap.run_state;
        measured = measure_text(sternbild::fonts().mono, sternbild::font_size::ui_small, text);
        pad_x = std::round(4.0f * scale);
        half = std::max(3.0f, std::round(3.5f * scale));
        outer_half = half + std::max(2.0f, std::round(2.5f * scale));
        mark_box = std::ceil(outer_half * 2.0f + 2.0f);
        gap = std::round(6.0f * scale);
        width = std::ceil(pad_x + mark_box + gap + measured.size.x + pad_x);
    }
};

}  // namespace

float status_heartbeat_width(const HeartbeatSnapshot& snap) { return HeartbeatSizes(snap).width; }

ImRect draw_status_heartbeat(const HeartbeatSnapshot& snap,
                             bool* out_clicked,
                             bool has_launch_log) {
    if (out_clicked) *out_clicked = false;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (!window || window->SkipItems) return ImRect();

    const float scale = sternbild::ui_scale();
    const bool live_active = (snap.run_state == "running" || snap.run_state == "stepping");
    const bool starting = (snap.run_state == "starting");
    const bool disconnected = (snap.run_state == "disconnected");
    const HeartbeatSizes sizes(snap);
    const auto& [text, mt, pad_x, half, outer_half, mark_box, gap, width] = sizes;
    const float height = std::ceil(std::max(mt.size.y + std::round(2.0f * scale), mark_box));
    const float text_offset_y = std::floor((height - mt.size.y) * 0.5f);
    const float drop = std::max(0.0f, window->DC.CurrLineTextBaseOffset - text_offset_y);

    float y_pos = std::floor(window->DC.CursorPos.y + drop);
    const float win_bottom = window->Pos.y + window->Size.y;
    if (window->Size.y <= sternbild::metric::status_bar + 4.0f && y_pos + height > win_bottom - 1.0f) {
        y_pos = std::floor(window->Pos.y + 1.0f + std::max(0.0f, (window->Size.y - 1.0f - height) * 0.5f));
    }
    const ImVec2 pos(std::floor(window->DC.CursorPos.x), y_pos);
    const ImRect bb(pos, ImVec2(pos.x + width, pos.y + height));

    ImGui::ItemSize(ImVec2(width, height + drop), text_offset_y + drop);
    const ImGuiID id = window->GetID("##alive_heartbeat");
    if (!ImGui::ItemAdd(bb, id)) return bb;

    bool hovered = false;
    bool held = false;
    const bool pressed = caliper_ui::pressed("alive:status-heartbeat", ImGui::ButtonBehavior(bb, id, &hovered, &held));
    if (out_clicked) *out_clicked = pressed;

    ImDrawList* dl = window->DrawList;
    if (hovered && (has_launch_log || out_clicked != nullptr)) {
        dl->AddRectFilled(bb.Min, bb.Max, styled_col(held ? sternbild::col::plate : sternbild::col::plate_hover));
        draw_box_1px(dl, bb, styled_col(sternbild::col::rule));
    }

    const ImVec2 centre(std::floor(bb.Min.x + pad_x + mark_box * 0.5f) + 0.5f,
                        std::floor((bb.Min.y + bb.Max.y) * 0.5f) + 0.5f);

    if (live_active) {
        if (snap.pulse > 0.0f) {
            const float clamped = std::clamp(snap.pulse, 0.0f, 1.0f);
            const int alpha = std::clamp(static_cast<int>(std::lround(clamped * 215.0f)), 28, 215);
            sternbild::diamond(dl,
                               centre,
                               outer_half,
                               styled_col(sternbild::with_alpha(sternbild::col::live_mark, alpha)),
                               false);
        }
        sternbild::diamond(dl, centre, half, styled_col(sternbild::col::live_mark), true);
    } else if (starting) {
        sternbild::diamond(dl, centre, half, styled_col(sternbild::col::live_mark), false);
    } else {
        const ImU32 still_col = disconnected ? sternbild::col::warning : sternbild::col::secondary;
        sternbild::diamond(dl, centre, half, styled_col(still_col), false);
    }

    const ImU32 text_col =
        (live_active || starting) ? sternbild::col::parchment
                                  : (disconnected ? sternbild::col::warning : sternbild::col::secondary);
    draw_text_sv(dl,
                 mt.font,
                 mt.font_size,
                 ImVec2(bb.Min.x + pad_x + mark_box + gap, bb.Min.y + text_offset_y),
                 text_col,
                 text);

    if (has_launch_log) {
        draw_tooltip_text("Click to view launch log", sternbild::col::parchment, false);
    }
    return bb;
}

}  // namespace caliper_alive
