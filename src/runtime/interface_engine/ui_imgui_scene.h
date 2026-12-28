// A scene owns the viewport, its draw channels, the fallback camera and the count of staged bytes.
// The piece thread borrows the scene provider. If the provider refuses the viewport, begin returns false.
#pragma once

#include "protocol/base/thread_role.h"
#include "runtime/interface_engine/ui_backend.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cstddef>
#include <string_view>
#include <tuple>
#include <utility>

namespace caliper_ui {

struct UiLookColors;
class UiSceneProvider;

class ImGuiScene {
public:
    void delegate(ImRect bounds, ImVec2 size, ImRect panel);
    bool begin(ImRect bounds, ImRect panel, const UiSceneOpts& opts, const UiCanvasInput& input,
               UiSceneProvider* provider, std::string_view panel_id, std::string_view id, const UiLookColors& look);
    void stage_points(UiSceneProvider* provider, std::string_view id, const UiScenePoints& pts);
    void stage_lines(UiSceneProvider* provider, std::string_view id, const UiSceneLines& lines);
    std::pair<float, float> world_to_pixels(double x, double y) const;
    std::tuple<double, double, double> pixels_to_world(float px, float py, double z) const;
    // Only a local viewport supplies a texture for the backend to retain.
    bool finish(UiSceneProvider* provider, const UiLookColors& look);
    void abort(UiSceneProvider* provider);

    void suppress_next_drag(bool suppress) { thread_.check(); next_scene_suppress_left_drag_ = suppress; }
    bool open() const { thread_.check(); return scene_open_; }
    std::size_t staged_bytes() const { thread_.check(); return scene_staged_bytes_; }
    ImDrawList* draw_list() const { thread_.check(); return scene_draw_list_; }
    ImRect clip() const { thread_.check(); return {scene_clip_min_, scene_clip_max_}; }
    ImVec2 origin() const { thread_.check(); return scene_rect_min_; }
    UiCanvasRect rect() const { thread_.check(); return scene_rect_; }
    UiCanvasInput canvas_input() const { thread_.check(); return last_scene_input_.canvas; }
    UiSceneInput input() const { thread_.check(); return last_scene_input_; }

private:
    caliper_host::ThreadRole thread_;
    std::size_t scene_staged_bytes_ CALIPER_GUARDED_BY(thread_) = 0;
    bool next_scene_suppress_left_drag_ CALIPER_GUARDED_BY(thread_) = false;
    bool scene_open_ CALIPER_GUARDED_BY(thread_) = false;
    bool scene_delegated_ CALIPER_GUARDED_BY(thread_) = false;
    bool scene_splitter_active_ CALIPER_GUARDED_BY(thread_) = false;
    ImDrawList* scene_draw_list_ CALIPER_GUARDED_BY(thread_) = nullptr;
    ImDrawListSplitter scene_splitter_ CALIPER_GUARDED_BY(thread_){};
    ImVec2 scene_clip_min_ CALIPER_GUARDED_BY(thread_){0.0f, 0.0f};
    ImVec2 scene_clip_max_ CALIPER_GUARDED_BY(thread_){0.0f, 0.0f};
    ImVec2 scene_rect_min_ CALIPER_GUARDED_BY(thread_){0.0f, 0.0f};
    UiCanvasRect scene_rect_ CALIPER_GUARDED_BY(thread_){};
    UiSceneInput last_scene_input_ CALIPER_GUARDED_BY(thread_){};
    double fallback_center_x_ CALIPER_GUARDED_BY(thread_) = 0.0;
    double fallback_center_y_ CALIPER_GUARDED_BY(thread_) = 0.0;
    double fallback_half_height_ CALIPER_GUARDED_BY(thread_) = 1.25;
    bool fallback_y_down_ CALIPER_GUARDED_BY(thread_) = false;
};

}  // namespace caliper_ui
