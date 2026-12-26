// Points and lines can share a path. Only the current frame lends their source.
#include "runtime/live/staged_marks.h"

#include "caliper/live_net.h"
#include "compute/gfx/recording_backend.h"
#include "protocol/net/wire.h"
#include "runtime/live/live_scene.h"

#include <doctest/doctest.h>

#include <cstdint>

namespace caliper_live_views {

TEST_CASE("a viewport releases source data and clears only the absent part of a path") {
    caliper_gfx::RecordingBackend backend;
    SceneView view(backend, nullptr);
    caliper_net::wire::SceneView description;
    description.space = CALIPER_NET_SPACE_2D;
    description.up = "+y";
    view.describe(description);
    StagedMarks marks;
    const float rows[][2] = {{1, 2}, {4, 5}};
    caliper_ui::UiSceneSourcePoints points;
    points.source.shape = {2, 2};
    points.source.dtype = caliper_ui::UiRawDType::f32;
    points.source.data = reinterpret_cast<const std::uint8_t*>(rows);
    points.source.byte_len = sizeof(rows);
    caliper_ui::UiSceneSourceLines lines;
    lines.source = points.source;

    marks.begin_frame();
    marks.stage_points_source(view, false, {}, "trail", points);
    marks.stage_lines_source(view, false, {}, "trail", lines);
    marks.clear_stale(view);
    REQUIRE(marks.parts().size() == 2);
    const auto& point = marks.parts().at({"luau/trail", false});
    CHECK(point.read_pos(1)[0] == 4);
    marks.release_sources();
    CHECK(point.source.data == nullptr);

    marks.begin_frame();
    marks.stage_points_source(view, false, {}, "trail", points);
    marks.clear_stale(view);
    REQUIRE(marks.parts().size() == 1);
    CHECK(marks.parts().begin()->second.source.data == points.source.data);
    CHECK(marks.part_paths().at("luau/trail") == "trail");

    marks.begin_frame();
    marks.clear_stale(view);
    CHECK(marks.parts().empty());
    CHECK(marks.part_paths().empty());
}

}  // namespace caliper_live_views
