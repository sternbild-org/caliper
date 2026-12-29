// A missing panel must fail before the renderer needs a canvas.
#include "runtime/blueprint_runtime/offscreen_panel_renderer.h"

#include "core/session/resolve.h"

#include <doctest/doctest.h>

TEST_CASE("a missing panel returns its name and no PNG") {
    caliper_host::OffscreenPanelRenderer renderer;
    caliper_builder::PanelData data;
    data.panel = "missing";
    // Use the minimum width and height of panel.render in registry/commands.toml.
    const auto png = renderer.render_panel({}, data, 64, 64);
    CHECK(png.error == "The blueprint has no panel missing.");
    CHECK(png.png.empty());
}
