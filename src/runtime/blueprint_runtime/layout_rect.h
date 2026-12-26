#pragma once
// layout_rect.h: a plain rectangle of the builder's layouts (inline_chat_surface.h,
// chat_display.h, approval_strip.h) and the text measure they take, without ImGui.
#include <functional>
#include <string>

namespace caliper_host {

enum class WidgetFont { label, key, mono, tag };
using WidgetMeasure = std::function<float(const std::string& text, WidgetFont font)>;

struct WidgetRect {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool empty() const { return w <= 0.0f || h <= 0.0f; }
    bool contains(const WidgetRect& r) const {
        return r.x >= x && r.y >= y && r.right() <= right() + 0.01f && r.bottom() <= bottom() + 0.01f;
    }
    bool overlaps(const WidgetRect& r) const {
        return !empty() && !r.empty() && r.x < right() && x < r.right() && r.y < bottom() && y < r.bottom();
    }
};

}  // namespace caliper_host
