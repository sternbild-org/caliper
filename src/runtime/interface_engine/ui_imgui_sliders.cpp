// Integer and floating-point sliders use the same track and value column.
#include "runtime/interface_engine/ui_imgui_sliders.h"

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_imgui.h"
#include "runtime/interface_engine/ui_imgui_controls.h"
#include "runtime/interface_engine/ui_imgui_field_row.h"
#include "runtime/interface_engine/ui_imgui_internal.h"
#include "runtime/ui/sternbild_theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <type_traits>
#include <utility>

namespace caliper_ui::sliders {
namespace {

template <class T>
std::string format_value(const char* fmt, T value) {
    char buf[128];
    const int n = std::snprintf(buf, sizeof(buf), fmt, value);
    return n > 0 ? std::string(buf, std::min<std::size_t>(static_cast<std::size_t>(n), sizeof(buf) - 1)) : std::string();
}

template <class Value, class Draw>
bool draw_slider(UiSliderEdits* edits, ImGuiID id, Value& value, Draw draw) {
    return edits ? edits->draw_track(id, value, draw) : draw();
}

double range_value_to_norm(double v, double lo, double hi, bool logarithmic) {
    if (hi <= lo)
        return 0.0;
    const double c = std::clamp(v, lo, hi);
    if (logarithmic && lo > 0.0 && hi > lo) {
        const double llo = std::log(lo);
        const double lhi = std::log(hi);
        if (lhi > llo)
            return std::clamp((std::log(c) - llo) / (lhi - llo), 0.0, 1.0);
    }
    return std::clamp((c - lo) / (hi - lo), 0.0, 1.0);
}

double range_norm_to_value(double t, double lo, double hi, bool logarithmic) {
    if (hi <= lo)
        return lo;
    const double u = std::clamp(t, 0.0, 1.0);
    if (logarithmic && lo > 0.0 && hi > lo) {
        const double llo = std::log(lo);
        const double lhi = std::log(hi);
        return std::clamp(std::exp(llo + u * (lhi - llo)), lo, hi);
    }
    return std::clamp(lo + u * (hi - lo), lo, hi);
}

bool slider_will_open_temp_input(ImGuiID track_id, ImVec2 track_min, ImVec2 track_max) {
    if (ImGui::TempInputIsActive(track_id))
        return true;
    ImGuiContext* g = ImGui::GetCurrentContext();
    ImGuiWindow* win = ImGui::GetCurrentWindow();
    if (!g || !win || win->SkipItems)
        return false;
    if ((g->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0)
        return false;
    if (g->NavActivateId == track_id && (g->NavActivateFlags & ImGuiActivateFlags_PreferInput) != 0)
        return true;
    if (g->IO.KeyCtrl &&
        g->HoveredWindow == win &&
        (g->ActiveId == 0 || g->ActiveId == track_id) &&
        ImGui::IsMouseHoveringRect(track_min, track_max) &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        return true;
    }
    return false;
}

// Keep SliderScalar's layout, navigation and text input. Paint its grab
// separately so that replay can move exactly these vertices, below the text.
template <class Value>
bool live_track(UiSliderFrame& frame, ImGuiID id, const char* label, Value shown, Value& current, Value lo, Value hi,
                const char* format, ImGuiSliderFlags flags, bool& released) {
    constexpr bool integer = std::is_same_v<Value, int>;
    constexpr auto type = integer ? ImGuiDataType_S32 : ImGuiDataType_Double;
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImU32(0));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImU32(0));
    ImGui::PushStyleColor(ImGuiCol_Text, ImU32(0));
    const bool changed = ImGui::SliderScalar(label, type, &current, &lo, &hi, format, flags);
    ImGui::PopStyleColor(3);
    if (!ImGui::IsItemVisible()) return changed;

    auto* window = ImGui::GetCurrentWindow();
    auto* list = window->DrawList;
    const auto& style = ImGui::GetStyle();
    const ImRect rect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    UiSliderTrack track{id, rect, window->ClipRect, (window->RootWindow->Flags & ImGuiWindowFlags_Popup) != 0,
                        integer, double(shown), double(current), double(lo), double(hi), format, flags,
                        style.GrabMinSize, style.LogSliderDeadzone, {window->ID, list->VtxBuffer.Size}, 0};
    const ImVec2 offset(-frame.origin.x, -frame.origin.y);
    track.rect.Translate(offset);
    track.clip.Translate(offset);
    double position = track.shown;
    auto grab = track.grab(position);
    track.grab_x = grab.Min.x;
    grab.Translate(frame.origin);
    if (grab.GetWidth() > 0) {
        const auto color = ImGui::IsItemActive() ? ImGuiCol_SliderGrabActive : ImGuiCol_SliderGrab;
        list->AddRectFilled(grab.Min, grab.Max, ImGui::GetColorU32(color), style.GrabRounding);
    }
    track.handle.end = list->VtxBuffer.Size;
    if (*format) {
        const auto text = format_value(format, shown);
        ImGui::RenderTextClipped(rect.Min, rect.Max, text.c_str(), nullptr, nullptr, {0.5f, 0.5f});
    }
    frame.tracks.push_back(std::move(track));

    auto& request = frame.request;
    if (request.id != id) return changed;
    if (request.pressed) {
        ImGui::SetFocusID(id, window);
        ImGui::FocusWindow(window);
    }
    released = std::exchange(request.released_after_edit, false);
    if (!std::exchange(request.changed, false)) return changed;
    request.value = std::clamp(request.value, double(lo), double(hi));
    current = static_cast<Value>(request.value);
    return true;
}

template <class Value>
std::pair<Value, bool> draw_value(ImGuiUiBackend& ui, ImGuiFieldRow& fields, UiSliderEdits* edits,
                                  const UiLookColors& look, std::string_view label, Value value,
                                  Value min_v, Value max_v, const UiSliderOptions& opts) {
    const std::string label_str(label);
    Value lo = min_v;
    Value hi = max_v;
    if (lo > hi)
        std::swap(lo, hi);
    Value current = value;
    constexpr bool integer = std::is_same_v<Value, int>;
    const char* kind = integer ? "slider_int" : "slider";
    const char* fmt = opts.format.empty() ? (integer ? "%d" : "%.3f") : opts.format.c_str();
    ImGuiSliderFlags flags = ImGuiSliderFlags_AlwaysClamp;
    if (opts.logarithmic)
        flags |= ImGuiSliderFlags_Logarithmic;

    bool released = false;
    Value number = value;
    const auto draw = [&](ImGuiID track, const char* id, const char* format, bool editing_text) {
        return draw_slider(edits, track, current, [&] {
            const bool enabled = !(ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled);
            if (edits && edits->live && enabled && !editing_text) {
                return live_track(*edits->live, track, id, value, current, lo, hi, format, flags, released);
            }
            constexpr auto type = std::is_same_v<Value, int> ? ImGuiDataType_S32 : ImGuiDataType_Double;
            const bool changed = ImGui::SliderScalar(id, type, &current, &lo, &hi, format, flags);
            number = current;
            return changed;
        });
    };

    const char* raw = label_str.c_str();
    const char* label_end = ImGui::FindRenderedTextEnd(raw);
    if (label_end <= raw) {
        const auto track = ImGui::GetID(raw);
        const auto pos = ImGui::GetCursorScreenPos();
        const ImVec2 end(pos.x + ImGui::CalcItemWidth(), pos.y + ImGui::GetFrameHeight());
        const bool changed = draw(track, raw, fmt, slider_will_open_temp_input(track, pos, end));
        if (released) fields.capture_item(true);
        ui.record_last_item(kind, label_str);
        return {current, changed};
    }

    const std::string_view vis_label(raw, static_cast<std::size_t>(label_end - raw));
    const float total_w = fields.consume_width();
    const float value_w = std::max(ui.text_width(format_value(fmt, lo), true), ui.text_width(format_value(fmt, hi), true));
    const auto m = ImGuiFieldRow::metrics(total_w, value_w, /*number=*/true, look);
    const ImVec2 origin = ImFloor(ImGui::GetCursorScreenPos());
    const float row_h = ImGui::GetFrameHeight();

    ImGui::PushID(raw);
    ImGui::BeginGroup();
    if (m.label_w > 0.0f)
        ImGuiFieldRow::draw_column(ui, look, ImGuiFieldRow::Column::Label, origin, m.label_w, row_h, vis_label);

    const float ctrl_x = origin.x + m.label_w + m.label_gap;
    const ImVec2 track_pos(ctrl_x, origin.y);
    ImGui::SetCursorScreenPos(track_pos);
    ImGui::SetNextItemWidth(m.control_w);

    const ImGuiID track_id = ImGui::GetID("##track");
    const bool editing_text =
        slider_will_open_temp_input(track_id, track_pos, ImVec2(ctrl_x + m.control_w, origin.y + row_h));
    // The number column supplies the display format. Keep full precision during a floating-point drag.
    if (!integer && !editing_text)
        flags |= ImGuiSliderFlags_NoRoundToFormat;
    const bool changed = draw(track_id, "##track", editing_text ? fmt : "", editing_text);
    fields.capture_item(released);
    const ImVec2 track_min = ImGui::GetItemRectMin();
    const ImVec2 track_max = ImGui::GetItemRectMax();

    if (m.value_w > 0.0f) {
        const float val_x = ctrl_x + m.control_w + m.value_gap;
        ImGuiFieldRow::draw_column(ui, look, ImGuiFieldRow::Column::Value,
                                   ImVec2(val_x, origin.y), m.value_w, row_h, format_value(fmt, number));
    }

    ImGui::EndGroup();
    ImGui::PopID();
    ui.record_rect_item(kind, label_str, track_min, track_max);
    return {current, changed};
}

}  // namespace

float width(std::string_view label) {
    const bool labeled = !label.empty() && label.substr(0, 2) != "##";
    return labeled ? controls::labeled_row_width() : controls::field_width({});
}

std::pair<double, bool> draw(ImGuiUiBackend& ui, ImGuiFieldRow& fields, UiSliderEdits* edits,
                          const UiLookColors& look, std::string_view label, double value,
                          double min_v, double max_v, const UiSliderOptions& opts) {
    return draw_value(ui, fields, edits, look, label, value, min_v, max_v, opts);
}

std::pair<int, bool> draw(ImGuiUiBackend& ui, ImGuiFieldRow& fields, UiSliderEdits* edits,
                          const UiLookColors& look, std::string_view label, int value,
                          int min_v, int max_v, const UiSliderOptions& opts) {
    return draw_value(ui, fields, edits, look, label, value, min_v, max_v, opts);
}

std::tuple<double, double, bool> range(
    ImGuiUiBackend& ui, ImGuiFieldRow& fields, const UiLookColors& look, std::string_view label,
    double lo, double hi, double min_v, double max_v, const UiSliderOptions& opts) {
    const std::string label_str(label);
    if (min_v > max_v)
        std::swap(min_v, max_v);
    const double clamped_lo = std::max(min_v, std::min(max_v, lo));
    const double clamped_hi = std::max(clamped_lo, std::min(max_v, hi));
    const char* fmt = opts.format.empty() ? "%.3f" : opts.format.c_str();

    const char* raw = label_str.c_str();
    const char* label_end = ImGui::FindRenderedTextEnd(raw);
    if (label_end <= raw) {
        float flo = static_cast<float>(clamped_lo);
        float fhi = static_cast<float>(clamped_hi);
        const float fmin = static_cast<float>(min_v);
        const float fmax = static_cast<float>(max_v);
        float speed = static_cast<float>((max_v - min_v) * 0.005);
        if (speed <= 0.0f || !std::isfinite(speed))
            speed = 0.01f;

        ImGuiSliderFlags flags = ImGuiSliderFlags_AlwaysClamp;
        if (opts.logarithmic)
            flags |= ImGuiSliderFlags_Logarithmic;

        const bool changed = ImGui::DragFloatRange2(
            raw,
            &flo,
            &fhi,
            speed,
            fmin,
            fmax,
            fmt,
            nullptr,
            flags);
        ui.record_last_item("range", label_str);

        if (!changed)
            return {clamped_lo, clamped_hi, false};

        double next_lo = std::max(min_v, std::min(max_v, static_cast<double>(flo)));
        double next_hi = std::max(min_v, std::min(max_v, static_cast<double>(fhi)));
        if (next_lo > next_hi)
            next_hi = next_lo;
        return {next_lo, next_hi, true};
    }

    const std::string_view vis_label(raw, static_cast<std::size_t>(label_end - raw));
    const float total_w = fields.consume_width();
    const float end_w = std::max(ui.text_width(format_value(fmt, min_v), true), ui.text_width(format_value(fmt, max_v), true));
    const auto m = ImGuiFieldRow::metrics(total_w, 2.0f * end_w + ui.text_width("..", true), /*number=*/true, look);
    const ImVec2 origin = ImFloor(ImGui::GetCursorScreenPos());
    const float row_h = ImGui::GetFrameHeight();

    ImGui::PushID(raw);
    ImGui::BeginGroup();
    if (m.label_w > 0.0f)
        ImGuiFieldRow::draw_column(ui, look, ImGuiFieldRow::Column::Label, origin, m.label_w, row_h, vis_label);

    const float ctrl_x = origin.x + m.label_w + m.label_gap;
    ImGui::SetCursorScreenPos(ImVec2(ctrl_x, origin.y));
    ImGui::InvisibleButton("##range_track", ImVec2(m.control_w, row_h));
    const ImGuiID track_id = ImGui::GetItemID();
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_None);
    const bool active = ImGui::IsItemActive();
    const ImVec2 track_min = ImGui::GetItemRectMin();
    const ImVec2 track_max = ImGui::GetItemRectMax();

    const float grab_pad = std::min(2.0f, std::max(0.0f, std::floor((m.control_w - 2.0f) * 0.25f)));
    const float inner_w = std::max(1.0f, m.control_w - 2.0f * grab_pad);
    const float desired_grab_w = std::min(
        std::max(8.0f, ImGui::GetStyle().GrabMinSize),
        std::max(4.0f, std::floor(m.control_w * 0.14f)));
    const float grab_w = std::clamp(desired_grab_w, 1.0f, inner_w);
    const float span_w = std::max(0.0f, inner_w - grab_w);

    double next_lo = clamped_lo;
    double next_hi = clamped_hi;
    bool changed = false;

    ImGuiStorage* storage = ImGui::GetStateStorage();
    int active_handle = storage->GetInt(track_id, 0);
    if (ImGui::IsItemActivated()) {
        const float mx = ImGui::GetIO().MousePos.x;
        const float t0 = static_cast<float>(range_value_to_norm(next_lo, min_v, max_v, opts.logarithmic));
        const float t1 = static_cast<float>(range_value_to_norm(next_hi, min_v, max_v, opts.logarithmic));
        const float cx0 = track_min.x + grab_pad + t0 * span_w + grab_w * 0.5f;
        const float cx1 = track_min.x + grab_pad + t1 * span_w + grab_w * 0.5f;
        active_handle = (std::fabs(mx - cx0) <= std::fabs(mx - cx1)) ? 1 : 2;
        storage->SetInt(track_id, active_handle);
    }
    if (active && max_v > min_v && span_w > 0.0f) {
        const float mx = ImGui::GetIO().MousePos.x;
        if (ImGui::IsMousePosValid(&ImGui::GetIO().MousePos)) {
            const double norm = static_cast<double>((mx - (track_min.x + grab_pad + grab_w * 0.5f)) / span_w);
            const double target = range_norm_to_value(norm, min_v, max_v, opts.logarithmic);
            if (active_handle == 1) {
                const double cand = std::min(target, next_hi);
                if (std::fabs(cand - next_lo) > 1e-12) {
                    next_lo = cand;
                    changed = true;
                }
            } else {
                const double cand = std::max(target, next_lo);
                if (std::fabs(cand - next_hi) > 1e-12) {
                    next_hi = cand;
                    changed = true;
                }
            }
        }
        if (changed)
            ImGui::MarkItemEdited(track_id);
    } else if (!active) {
        active_handle = 0;
    }

    fields.capture_item();

    if (ImDrawList* dl = ImGui::GetWindowDrawList()) {
        const ImU32 frame_col = ImGui::GetColorU32(
            active ? ImGuiCol_FrameBgActive : hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
        const ImU32 rule_col = look.rule ? look.rule : sternbild::col::rule;
        const ImU32 band = controls::has_custom_accent(look.accent)
            ? sternbild::with_alpha(look.accent, 96) : sternbild::col::selection_surface;
        const ImU32 grab_idle = ImGui::GetColorU32(ImGuiCol_SliderGrab);
        const ImU32 grab_act = ImGui::GetColorU32(ImGuiCol_SliderGrabActive);

        dl->AddRectFilled(track_min, track_max, frame_col, ImGui::GetStyle().FrameRounding);
        dl->AddRect(track_min, track_max, rule_col, ImGui::GetStyle().FrameRounding, ImDrawFlags_None, 1.0f);

        const float t0 = static_cast<float>(range_value_to_norm(next_lo, min_v, max_v, opts.logarithmic));
        const float t1 = static_cast<float>(range_value_to_norm(next_hi, min_v, max_v, opts.logarithmic));
        const float min_handle_x = track_min.x + grab_pad;
        const float max_handle_x = std::max(min_handle_x, track_max.x - grab_pad - grab_w);
        const float x0 = std::clamp(std::floor(min_handle_x + t0 * span_w), min_handle_x, max_handle_x);
        const float x1 = std::clamp(std::floor(min_handle_x + t1 * span_w), min_handle_x, max_handle_x);
        const float gy0 = track_min.y + grab_pad;
        const float gy1 = std::max(gy0 + 1.0f, track_max.y - grab_pad);

        const float bar_x0 = x0 + grab_w * 0.5f;
        const float bar_x1 = x1 + grab_w * 0.5f;
        if (bar_x1 > bar_x0 && gy1 - gy0 > 4.0f) {
            dl->AddRectFilled(
                ImVec2(bar_x0, gy0 + 2.0f),
                ImVec2(bar_x1, std::max(gy0 + 3.0f, gy1 - 2.0f)),
                band);
        }
        dl->AddRectFilled(
            ImVec2(x0, gy0),
            ImVec2(x0 + grab_w, gy1),
            (active && active_handle == 1) ? grab_act : grab_idle,
            ImGui::GetStyle().GrabRounding);
        dl->AddRectFilled(
            ImVec2(x1, gy0),
            ImVec2(x1 + grab_w, gy1),
            (active && active_handle == 2) ? grab_act : grab_idle,
            ImGui::GetStyle().GrabRounding);
    }

    if (m.value_w > 0.0f) {
        const std::string val_str = format_value(fmt, next_lo) + ".." + format_value(fmt, next_hi);
        const float val_x = ctrl_x + m.control_w + m.value_gap;
        ImGuiFieldRow::draw_column(ui, look, ImGuiFieldRow::Column::Value,
                                   ImVec2(val_x, origin.y), m.value_w, row_h, val_str);
    }

    ImGui::EndGroup();
    ImGui::PopID();
    ui.record_rect_item("range", label_str, track_min, track_max);
    return {next_lo, next_hi, changed};
}

}  // namespace caliper_ui::sliders
