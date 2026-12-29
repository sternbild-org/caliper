// Gesture keys distinguish canvases from plots and scenes. The hit cache uses the script canvas ID.
#include "runtime/interface_engine/ui_draw_scope.h"

#include "runtime/interface_engine/ui_backend.h"

#include <string>
#include <string_view>
#include <utility>

namespace caliper_ui {

std::string UiDrawScope::scope_key() const {
    return canvas_open() ? "canvas:" + id_ : id_;
}

std::string UiDrawScope::last_hit(std::string_view id) const {
    const auto it = last_hits_.find(std::string(id));
    return it == last_hits_.end() ? std::string{} : it->second.id;
}

void UiDrawScope::begin(Surface surface, std::string_view id, UiGestureStore& gestures) {
    surface_ = surface;
    id_.assign(id.data(), id.size());
    space_ = UiCoordSpace::Pixels;
    transform_depth_ = 0;
    gestures.begin_scope(scope_key());
    const auto it = last_hits_.find(id_);
    hit_ = it == last_hits_.end() ? Hit{} : it->second;
}

void UiDrawScope::stage_hit(UiBackend& backend, UiGestureStore& gestures) {
    const auto ptr = backend.gesture_pointer();
    const std::string hit = backend.canvas_hit();
    if (!id_.empty()) {
        staged_hits_[id_] = Hit{hit, ptr.local_x, ptr.local_y, ptr.valid};
        gestures.end_scope(id_);
    }
}

std::string UiDrawScope::finish_canvas(UiBackend& backend, UiGestureStore& gestures) {
    const auto ptr = backend.gesture_pointer();
    const std::string key = scope_key();
    std::string hit = backend.canvas_finish();
    if (!id_.empty())
        staged_hits_[id_] = Hit{hit, ptr.local_x, ptr.local_y, ptr.valid};
    gestures.end_scope(key);
    end();
    return hit;
}

void UiDrawScope::end() {
    surface_ = Surface::None;
    id_.clear();
    hit_ = {};
    space_ = UiCoordSpace::Pixels;
    transform_depth_ = 0;
}

void UiDrawScope::reset_frame() {
    end();
    staged_hits_.clear();
}

void UiDrawScope::publish_hits() {
    last_hits_.clear();
    for (auto& entry : staged_hits_) {
        if (!entry.second.id.empty())
            last_hits_.emplace(entry.first, std::move(entry.second));
    }
    staged_hits_.clear();
}

void UiDrawScope::clear() {
    reset_frame();
    last_hits_.clear();
}

}  // namespace caliper_ui
