// A reverse drag selects the cells it covers inside the payload.
#include "runtime/live/live_images.h"

#include "runtime/live/live_panel_gesture.h"
#include "runtime/live/live_panel_store.h"

#include <doctest/doctest.h>

#include <string>

namespace caliper_live_views {

TEST_CASE("an image reports the clipped cell range in source coordinates") {
    View view;
    view.name = "image";
    Gesture drag;
    drag.d0x = 5.0;
    drag.d0y = 2.5;
    drag.d1x = 1.5;
    drag.d1y = -1.0;
    std::string detail;
    const EventSink sink = [&](const LiveEvent& event) { detail = event.detail; };

    Images::select(view, 3, 4, drag, sink);
    CHECK(detail == R"({"rows":[0,3],"cols":[1,4]})");
    CHECK(view.sel_r0 == 0);
    CHECK(view.sel_r1 == 3);
    CHECK(view.sel_c0 == 1);
    CHECK(view.sel_c1 == 4);
    view.reset_image(sink, "image");
    CHECK(detail == "{}");
    CHECK(view.sel_r0 == view.sel_r1);
    CHECK(view.sel_c0 == view.sel_c1);
}

}  // namespace caliper_live_views
