// Assign text regions and track scroll depth for one piece.
// Only the thread that draws the piece can use this object. The backend records the text.
// The root region stays open even if a caller requests an extra close.
#pragma once

#include "protocol/base/thread_role.h"

#include <vector>

namespace caliper_ui {

class UiTextRegions {
public:
    struct Window {
        int id;
        bool check_vertical_clip;
    };

    void enter_window(bool scroll);
    void leave_window(bool scroll);
    void enter_scroll_table();
    void leave_scroll_table();
    Window window() const;

    void begin_plot();
    void begin_canvas();
    void begin_scene();
    int plot() const;
    int canvas() const;
    int scene() const;

private:
    int next() CALIPER_REQUIRES(thread_);

    caliper_host::ThreadRole thread_;
    int next_region_id_ CALIPER_GUARDED_BY(thread_) = 1;
    std::vector<int> windows_ CALIPER_GUARDED_BY(thread_){0};
    int scroll_depth_ CALIPER_GUARDED_BY(thread_) = 0;
    int table_scroll_depth_ CALIPER_GUARDED_BY(thread_) = 0;
    int plot_ CALIPER_GUARDED_BY(thread_) = 0;
    int canvas_ CALIPER_GUARDED_BY(thread_) = 0;
    int scene_ CALIPER_GUARDED_BY(thread_) = 0;
};

}  // namespace caliper_ui
