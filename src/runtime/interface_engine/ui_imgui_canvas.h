// Reserve a canvas and keep its bounds, clip rectangle and image count for one piece.
// Only the thread that draws the piece can use this object. The backend owns the vector surface.
// A closed canvas or an empty clip rectangle has no draw list.
#pragma once

#include "protocol/base/thread_role.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>

namespace caliper_ui {

class ImGuiCanvas {
public:
    ImRect open(const char* id, float w, float h, const ImRect& panel);
    void close();
    ImRect bounds() const;
    ImRect clip() const;
    ImDrawList* draw_list() const;
    void push_clip(ImDrawList& list) const;
    std::size_t next_image();

private:
    caliper_host::ThreadRole thread_;
    ImRect bounds_ CALIPER_GUARDED_BY(thread_);
    ImRect clip_ CALIPER_GUARDED_BY(thread_);
    bool open_ CALIPER_GUARDED_BY(thread_) = false;
    std::size_t image_count_ CALIPER_GUARDED_BY(thread_) = 0;
};

}  // namespace caliper_ui
