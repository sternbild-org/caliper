// The display owns the drag. A private draw takes one request and returns
// the tracks of its complete picture. No draw list crosses the thread boundary.
#pragma once

#include <imgui_internal.h>

#include <cstdint>
#include <string>
#include <vector>

namespace caliper_ui {

struct UiSliderMotion {
    ImGuiID window = 0;
    int first = 0, end = 0;
    float dx = 0;
};

struct UiSliderTrack {
    ImGuiID id;
    ImRect rect, clip;
    bool popup, integer;
    double shown, value, lo, hi;
    std::string format;
    ImGuiSliderFlags flags;
    float grab_min_size, log_deadzone;
    UiSliderMotion handle;
    float grab_x;

    ImRect grab(double& position, float* click_offset = nullptr, bool press = false) const;
};

struct UiSliderRequest {
    ImGuiID id = 0;
    double value = 0;
    std::uint64_t sequence = 0;
    bool pressed = false;
    bool changed = false;
    bool released_after_edit = false;
};

struct UiSliderFrame {
    ImVec2 origin;
    std::int64_t step;
    UiSliderRequest request;
    std::vector<UiSliderTrack> tracks;
};

class UiSliderDrag {
public:
    bool press(ImVec2 pointer, bool popup);
    void move(ImVec2 pointer);
    void release();
    bool pending() const { return request_.id != 0; }
    UiSliderFrame dispatch(ImVec2 origin, std::int64_t step);
    void publish(UiSliderFrame&& frame);
    void discard(const UiSliderFrame& frame);
    UiSliderMotion motion() const;

private:
    void update(const UiSliderTrack& track, ImVec2 pointer, bool press);
    std::vector<UiSliderTrack> tracks_;
    ImGuiID active_ = 0;
    float offset_ = 0;
    double value_ = 0;
    bool edited_ = false;
    UiSliderRequest request_;
    std::uint64_t sequence_ = 0;
    UiSliderRequest preview_;
};

} // namespace caliper_ui
