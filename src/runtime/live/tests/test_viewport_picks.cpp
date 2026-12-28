// A click belongs to one frame. The pointer can hover across frames of the same view.
#include "runtime/live/viewport_picks.h"

#include "compute/gfx/recording_backend.h"
#include "runtime/live/live_scene.h"
#include "runtime/live/staged_marks.h"
#include "runtime/scene/camera.h"

#include <doctest/doctest.h>

#include <string>

namespace caliper_live_views {

TEST_CASE("a staged click reaches one frame and its hover ends with the view") {
    caliper_gfx::RecordingBackend backend;
    SceneView view(backend, nullptr);
    view.camera() = caliper_scene::PanZoom{};
    StagedMarks marks;
    const float x = 0, y = 0;
    caliper_ui::UiScenePoints point;
    point.key_space = "rows";
    point.count = 1;
    point.xs = &x;
    point.ys = &y;
    marks.stage_points(view, false, {}, "mark", point);

    const ProgramPaths paths;
    const std::string panel = "plot";
    const PickViewport viewport{marks, paths, panel, {}, {100, 100}, 100, 100, false, false, false, false};
    caliper_ui::UiCanvasInput canvas;
    canvas.x = canvas.y = 50;
    canvas.hovered = canvas.clicked.left = true;
    ViewportPicks picks;
    REQUIRE(picks.adopt_view_serial(1));
    REQUIRE(picks.try_immediate_staged_pick(view, viewport, canvas));
    caliper_ui::UiSceneInput out;
    picks.deliver(out, false);
    REQUIRE(out.pick);
    CHECK(out.pick->entity == "mark");
    CHECK_FALSE(picks.adopt_view_serial(1));
    picks.deliver(out, false);
    CHECK_FALSE(out.pick);
    REQUIRE(out.hover_pick);
    CHECK(out.hover_pick->panel == panel);
    CHECK(picks.adopt_view_serial(2));
    CHECK_FALSE(picks.hover());
}

}  // namespace caliper_live_views
