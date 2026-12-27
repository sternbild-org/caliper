// A hidden Linux window runs a command and publishes its frame without a swapchain image.
// The frame thread owns the renderer, its test dispatch and the temporary session.
#include "compute/gfx/vulkan_device.h"
#include "core/session/session.h"
#include "runtime/renderer/linux_vulkan.h"
#include "runtime/renderer/linux_vulkan_targets.h"
#include "support/builder/format_checks.h"
#include "support/glfw_background.h"
#include "support/test_temp.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

namespace {

struct Window {
    std::filesystem::path workspace = caliper_test::unique_temp_path("caliper-no-image");
    std::unique_ptr<caliper_host::HostRenderer> renderer = caliper_host::make_vulkan_renderer();
    GLFWwindow* handle = nullptr;

    ~Window() {
        renderer->shutdown();
        if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
        if (handle) glfwDestroyWindow(handle);
        glfwTerminate();
        std::error_code ec;
        std::filesystem::remove_all(workspace, ec);
    }
};

}  // namespace

TEST_CASE("A Linux pass without an image publishes the command after one image request of one tick") {
    REQUIRE(caliper_test::glfw_init_in_background(caliper_test::TestWindow::Native));
    Window window;
    auto& renderer = static_cast<caliper_host::LinuxVulkanRenderer&>(*window.renderer);
    renderer.window_hints();
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
    // A positive framebuffer suffices. The renderer never receives an image to draw.
    window.handle = glfwCreateWindow(1, 1, "No Image", nullptr, nullptr);
    REQUIRE(window.handle);
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    REQUIRE_MESSAGE(renderer.init(window.handle), renderer.start_error());

    static std::vector<uint64_t> waits;
    waits.clear();
    auto& acquire = renderer.device()->vk.vkAcquireNextImageKHR;
    const auto original = acquire;
    acquire = [](VkDevice, VkSwapchainKHR, uint64_t wait, VkSemaphore, VkFence, uint32_t*) {
        waits.push_back(wait);
        return VK_TIMEOUT;
    };

    using namespace caliper_builder;
    auto opened = Session::open(caliper_test::format_checks, window.workspace.string());
    REQUIRE_MESSAGE(opened.session, opened.error.message);
    CommandInvocation command;
    command.origin = CommandOrigin::ui;
    command.name = "blueprint.new";
    command.args = {{"title", "One Pass"}};
    auto result = opened.session->queue().submit(std::move(command));
    // The host drains commands before acquisition and publishes the frame after the image wait.
    opened.session->queue().drain();
    renderer.new_frame_with_input([&] { opened.session->publish_frame(); });
    acquire = original;
    int width, height;
    glfwGetFramebufferSize(window.handle, &width, &height);
    renderer.render(width, height);
    CHECK_FALSE(renderer.frame_waits().drawable);
    CHECK(waits == std::vector<uint64_t>{caliper_host::linux_vk::Targets::kImageWaitNs});
    const auto frame = opened.session->frame_snapshot();
    REQUIRE(frame);
    REQUIRE(frame->completed != 0);
    const auto answer = result.get();
    REQUIRE_MESSAGE(answer.ok, answer.error.message);
    CHECK(frame->completed == answer.completed);
    REQUIRE(frame->blueprint);
    CHECK(frame->blueprint->resolved.instrument.title == "One Pass");
}
