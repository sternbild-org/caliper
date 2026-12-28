// The desktop zoom maps the window to its whole framebuffer.
#include "runtime/ui/sternbild_theme.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <vector>

TEST_SUITE_BEGIN("settings");

TEST_CASE("agent settings: Interface Size maps both axes to the full framebuffer at one density") {
    ImGuiIO io;
    sternbild::DesktopZoom zoom;
    const std::vector<float> factors{1.0f, 1.0954451f, 1.2f, 1.3145341f, 1.44f};
    CHECK(zoom.factor() == doctest::Approx(1.2f));
    const auto check = [&](int w, int h, int fw, int fh) {
        io.DisplaySize = ImVec2(float(w), float(h));
        io.DisplayFramebufferScale = ImVec2(float(fw) / w, float(fh) / h);
        const ImVec2 units = zoom.apply(io);
        const float dpi = io.DisplayFramebufferScale.x;
        CHECK(io.DisplayFramebufferScale.y == dpi);
        CHECK(dpi == doctest::Approx(float(fw) / w * zoom.factor()));
        CHECK(io.DisplaySize.x == doctest::Approx(w * units.x));
        CHECK(io.DisplaySize.y == doctest::Approx(h * units.y));
        // Metal and Vulkan truncate these products. The SDK uses one dpi_scale.
        CHECK(int(io.DisplaySize.x * dpi) == fw);
        CHECK(int(io.DisplaySize.y * dpi) == fh);
    };
    for (zoom.half_steps = zoom.minimum; zoom.half_steps <= zoom.maximum; ++zoom.half_steps) {
        CAPTURE(zoom.half_steps);
        CHECK(zoom.factor() == doctest::Approx(factors.at(zoom.half_steps - zoom.minimum)));
        check(800, 1000, 1600, 2000);
        check(1201, 741, 1201, 741);
        check(1001, 701, 1251, 876);
    }
}

TEST_SUITE_END();
