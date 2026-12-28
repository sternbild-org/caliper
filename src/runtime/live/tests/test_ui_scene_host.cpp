// An aborted viewport returns the borrowed scene to its panel.
#include "runtime/live/ui_scene_host.h"

#include "compute/gfx/recording_backend.h"
#include "runtime/live/live_scene.h"

#include <doctest/doctest.h>

#include <string>

namespace caliper_live_views {

TEST_CASE("abort restores a borrowed scene and drops the active region gesture") {
    caliper_gfx::RecordingBackend backend;
    SceneView view(backend, nullptr);
    view.set_scale_bar(true);
    UiSceneHost host;
    host.set_panel_scene_resolver([&](const std::string&) {
        UiSceneHost::BorrowedScene scene;
        scene.view = &view;
        return scene;
    });
    caliper_ui::UiSceneOpts opts;
    opts.panel = "source";
    opts.interactive = false;
    opts.scale_bar = false;
    REQUIRE(host.begin_viewport("panel", "plot", {}, {320, 240}, opts, {}, {}).ok);
    caliper_ui::UiRegionGesture gesture;
    gesture.active = true;
    host.stage_region_gesture(gesture);
    REQUIRE(host.viewport_region_gesture("panel", "plot").has_value());
    CHECK_FALSE(view.scale_bar_on());

    host.abort_viewport();
    CHECK(view.scale_bar_on());
    CHECK_FALSE(host.viewport_region_gesture("panel", "plot").has_value());
}

}  // namespace caliper_live_views
