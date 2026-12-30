// Check capture results without a graphics device or a window.
#include "runtime/renderer/platform/vulkan_capture_request_linux.h"

#include <doctest/doctest.h>

using caliper_host::linux_vk::VulkanCaptureRequest;
using State = VulkanCaptureRequest::State;

TEST_CASE("a failed capture keeps the first reason after the poll") {
    VulkanCaptureRequest request;
    CHECK(request.idle());
    request.begin({});
    CHECK(request.pending());
    request.fail_pending("window closed");
    request.fail_pending("second failure");
    CHECK_FALSE(request.pending());
    CHECK_FALSE(request.idle());
    CHECK(request.take_failure() == State::Failed);
    CHECK(request.idle());
    CHECK(request.failure() == "window closed");
    request.begin({});
    CHECK(request.failure().empty());
    CHECK(request.finish(true) == State::Ready);
    CHECK(request.idle());
}

TEST_CASE("a renderer failure and a missing destination both end the request") {
    VulkanCaptureRequest request;
    request.begin("renderer stopped");
    CHECK(request.take_failure() == State::Failed);
    CHECK(request.failure() == "renderer stopped");
    request.begin({});
    CHECK(request.finish(false) == State::Failed);
    CHECK(request.idle());
    CHECK_FALSE(request.failure().empty());
    request.reset();
    CHECK(request.failure().empty());
}
