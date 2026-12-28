// The draw scope tracks the active surface and publishes its hits at the end of a successful frame.
// The piece thread owns the scope. The VM handles script errors and the backend owns the surface.
#pragma once

#include "runtime/interface_engine/ui_gestures.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>

namespace caliper_ui {

class UiBackend;

class UiDrawScope {
public:
    enum class Surface { None, Plot, Scene, Canvas, ReservedCanvas };

    bool active() const { return surface_ != Surface::None; }
    bool plot_open() const { return surface_ == Surface::Plot; }
    bool scene_open() const { return surface_ == Surface::Scene; }
    bool explicit_canvas() const { return surface_ == Surface::Canvas; }
    bool canvas_open() const { return explicit_canvas() || surface_ == Surface::ReservedCanvas; }
    UiCoordSpace space() const { return space_; }
    void set_space(UiCoordSpace value) { space_ = value; }
    bool has_transform() const { return transform_depth_ != 0; }
    void push_transform() { ++transform_depth_; }
    void pop_transform() { --transform_depth_; }

    const std::string& hit() const { return hit_.id; }
    bool has_hit_position() const { return hit_.has_pos; }
    float hit_x() const { return hit_.local_x; }
    float hit_y() const { return hit_.local_y; }
    std::string scope_key() const;
    std::string last_hit(std::string_view id) const;

    void begin(Surface surface, std::string_view id, UiGestureStore& gestures);
    void stage_hit(UiBackend& backend, UiGestureStore& gestures);
    std::string finish_canvas(UiBackend& backend, UiGestureStore& gestures);
    void end();
    void reset_frame();
    void publish_hits();
    void clear();

private:
    struct Hit {
        std::string id;
        float local_x = 0.0f;
        float local_y = 0.0f;
        bool has_pos = false;
    };

    Surface surface_ = Surface::None;
    UiCoordSpace space_ = UiCoordSpace::Pixels;
    std::size_t transform_depth_ = 0;
    std::string id_;
    Hit hit_;
    std::unordered_map<std::string, Hit> last_hits_;
    std::unordered_map<std::string, Hit> staged_hits_;
};

}  // namespace caliper_ui
