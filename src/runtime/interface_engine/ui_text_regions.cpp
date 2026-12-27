// A surface and a child window draw from the same sequence of region numbers.
#include "runtime/interface_engine/ui_text_regions.h"

namespace caliper_ui {

int UiTextRegions::next() {
    return next_region_id_++;
}

void UiTextRegions::enter_window(bool scroll) {
    thread_.check();
    windows_.push_back(next());
    if (scroll)
        ++scroll_depth_;
}

void UiTextRegions::leave_window(bool scroll) {
    thread_.check();
    if (windows_.size() > 1)
        windows_.pop_back();
    if (scroll && scroll_depth_ > 0)
        --scroll_depth_;
}

void UiTextRegions::enter_scroll_table() {
    thread_.check();
    ++table_scroll_depth_;
}

void UiTextRegions::leave_scroll_table() {
    thread_.check();
    if (table_scroll_depth_ > 0)
        --table_scroll_depth_;
}

UiTextRegions::Window UiTextRegions::window() const {
    thread_.check();
    return {windows_.back(), scroll_depth_ == 0 && table_scroll_depth_ == 0};
}

void UiTextRegions::begin_plot() {
    thread_.check();
    plot_ = next();
}

void UiTextRegions::begin_canvas() {
    thread_.check();
    canvas_ = next();
}

void UiTextRegions::begin_scene() {
    thread_.check();
    scene_ = next();
}

int UiTextRegions::plot() const {
    thread_.check();
    return plot_;
}

int UiTextRegions::canvas() const {
    thread_.check();
    return canvas_;
}

int UiTextRegions::scene() const {
    thread_.check();
    return scene_;
}

}  // namespace caliper_ui
