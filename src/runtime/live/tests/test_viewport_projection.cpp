// A piece can read its camera after the frame thread releases the view.
#include "runtime/live/viewport_projection.h"

#include "compute/gfx/recording_backend.h"
#include "runtime/live/live_scene.h"
#include "runtime/scene/camera.h"

#include <doctest/doctest.h>

namespace caliper_live_views {

TEST_CASE("a viewport keeps the original camera and aspect for a round trip") {
    const auto projection = [] {
        caliper_gfx::RecordingBackend backend;
        SceneView view(backend, nullptr);
        caliper_scene::PanZoom camera;
        camera.center[0] = 4;
        camera.center[1] = 3;
        camera.half_height = 2;
        camera.y_down = true;
        view.camera() = camera;
        return ViewportProjection(view, false, {10, 20}, {410, 220}, 400, 200);
    }();
    const auto [px, py] = projection.world_to_pixels(6, 2, 0);
    CHECK(px == 300);
    CHECK(py == 50);
    const auto [x, y, z] = projection.pixels_to_world(px, py, 7);
    CHECK(x == 6);
    CHECK(y == 2);
    CHECK(z == 7);
}

}  // namespace caliper_live_views
