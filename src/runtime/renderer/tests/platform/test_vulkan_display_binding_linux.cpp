// Check display loans without a window or a Vulkan device.
#include "runtime/renderer/platform/vulkan_display_binding_linux.h"

#include <doctest/doctest.h>

using caliper_host::linux_vk::Dispatch;
using caliper_host::linux_vk::Display;

TEST_CASE("a nested dispatch borrows the display only while its owner lives") {
    Dispatch outer;
    CHECK_FALSE(outer.active());
    {
        auto display = std::make_shared<Display>();
        outer.publish(display, false);
        Dispatch inner;
        CHECK(inner.active() == display);
    }
    CHECK_FALSE(outer.active());
}

TEST_CASE("window release and active display release are separate") {
    auto display = std::make_shared<Display>();
    Dispatch dispatch;
    dispatch.publish(display, true);
    dispatch.forget_window(display);
    CHECK(dispatch.active() == display);
    dispatch.forget_active();
    CHECK_FALSE(dispatch.active());
}
