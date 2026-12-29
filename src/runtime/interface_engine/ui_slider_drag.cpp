// Use Dear ImGui's slider math for both pointer input and replay. The display
// borrows no state from the private ImGui context of a suspended script.
#include "runtime/interface_engine/ui_slider_drag.h"

#include <algorithm>
#include <utility>

namespace caliper_ui {

ImRect UiSliderTrack::grab(double& position, float* click_offset, bool press) const {
    ImRect result;
    auto& g = *ImGui::GetCurrentContext();
    // The private style can differ from the display style. SliderBehavior
    // reads the active item's mouse state and writes its grab offset.
    const float size = std::exchange(g.Style.GrabMinSize, grab_min_size);
    const float deadzone = std::exchange(g.Style.LogSliderDeadzone, log_deadzone);
    const auto source = g.ActiveIdSource;
    const bool activated = g.ActiveIdIsJustActivated;
    const float offset = g.SliderGrabClickOffset;
    const auto item_flags = g.LastItemData.ItemFlags;
    if (click_offset) {
        g.ActiveIdSource = ImGuiInputSource_Mouse;
        g.ActiveIdIsJustActivated = press;
        g.SliderGrabClickOffset = *click_offset;
        g.LastItemData.ItemFlags = ImGuiItemFlags_None;
    }
    // An inactive ID asks only for the rectangle. The router owns the
    // active pointer, so it does not take an active ID from the host window.
    const ImGuiID item = click_offset ? g.ActiveId : ~g.ActiveId;
    if (integer) {
        int v = static_cast<int>(position), min = static_cast<int>(lo), max = static_cast<int>(hi);
        ImGui::SliderBehavior(rect, item, ImGuiDataType_S32, &v, &min, &max, format.c_str(), flags, &result);
        position = v;
    } else {
        ImGui::SliderBehavior(rect, item, ImGuiDataType_Double, &position, &lo, &hi, format.c_str(), flags, &result);
    }
    if (click_offset) *click_offset = g.SliderGrabClickOffset;
    g.Style.GrabMinSize = size;
    g.Style.LogSliderDeadzone = deadzone;
    g.ActiveIdSource = source;
    g.ActiveIdIsJustActivated = activated;
    g.SliderGrabClickOffset = offset;
    g.LastItemData.ItemFlags = item_flags;
    return result;
}

bool UiSliderDrag::press(ImVec2 pointer, bool popup) {
    for (auto it = tracks_.rbegin(); it != tracks_.rend(); ++it) {
        if (it->popup != popup || !it->rect.Contains(pointer) || !it->clip.Contains(pointer)) continue;
        value_ = preview_.id == it->id ? preview_.value : it->value;
        active_ = it->id;
        edited_ = false;
        // A second press on a pending handle must not erase the edit.
        if (request_.id != active_) {
            if (request_.changed) preview_ = {};
            request_ = {active_, value_};
        }
        request_.pressed = true;
        update(*it, pointer, true);
        return true;
    }
    return false;
}

void UiSliderDrag::move(ImVec2 pointer) {
    if (!active_ || !ImGui::IsMousePosValid(&pointer)) return;
    for (const auto& track : tracks_) {
        if (track.id != active_) continue;
        update(track, pointer, false);
        return;
    }
}

void UiSliderDrag::update(const UiSliderTrack& track, ImVec2 pointer, bool press) {
    auto& io = ImGui::GetIO();
    const auto saved = std::exchange(io.MousePos, pointer);
    const bool down = std::exchange(io.MouseDown[ImGuiMouseButton_Left], true);
    const double before = value_;
    track.grab(value_, &offset_, press);
    io.MouseDown[ImGuiMouseButton_Left] = down;
    io.MousePos = saved;
    if (before == value_) return;
    request_.id = active_;
    request_.value = value_;
    request_.changed = edited_ = true;
    request_.sequence = ++sequence_;
    preview_ = request_;
}

void UiSliderDrag::release() {
    if (active_ && edited_) {
        request_.id = active_;
        request_.released_after_edit = true;
    }
    active_ = 0;
    edited_ = false;
}

UiSliderFrame UiSliderDrag::dispatch(ImVec2 origin) {
    return {origin, std::exchange(request_, {}), {}};
}

void UiSliderDrag::discard(const UiSliderFrame& frame) {
    if (preview_.sequence == frame.request.sequence) preview_ = {};
}

void UiSliderDrag::publish(UiSliderFrame&& frame, bool accepted) {
    tracks_ = std::move(frame.tracks);
    accepted_ = {};
    // A draw already in flight has an older request. Its data can replace
    // the picture, but only a reply to this edit can settle its handle.
    if (preview_.id && preview_.sequence == frame.request.sequence) {
        if (accepted) {
            accepted_ = motion();
            for (auto& track : tracks_)
                if (track.id == preview_.id) track.value = preview_.value;
        }
        preview_ = {};
    }
    const auto missing = [&](ImGuiID id) {
        return id && std::none_of(tracks_.begin(), tracks_.end(), [id](const auto& t) { return t.id == id; });
    };
    if (missing(active_) || missing(preview_.id)) {
        active_ = 0;
        request_ = preview_ = {};
    }
}

UiSliderMotion UiSliderDrag::motion() const {
    if (preview_.id) {
        for (const auto& track : tracks_) {
            if (track.id != preview_.id) continue;
            auto span = track.handle;
            double value = preview_.value;
            span.dx = track.grab(value).Min.x - track.grab_x;
            return span;
        }
    }
    return accepted_;
}

} // namespace caliper_ui
