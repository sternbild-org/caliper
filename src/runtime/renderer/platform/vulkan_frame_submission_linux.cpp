// The window rotates through the frames. A canvas waits for its one slot before return.
#include "runtime/renderer/platform/vulkan_frame_submission_linux.h"

#include "compute/gfx/vulkan_backend.h"
#include "runtime/loading/load_frame.h"
#include "runtime/renderer/platform/vulkan_display_binding_linux.h"
#include "runtime/renderer/platform/vulkan_ui_textures_linux.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>

#include <stdexcept>
#include <string>
#include <vector>

namespace caliper_host::linux_vk {

VulkanFrameSubmission::VulkanFrameSubmission(caliper_gfx::VulkanDevice& device, GLFWwindow* w, VkSurfaceKHR surface)
    : d(device), targets(d), window(w) {
    targets.surface = surface;
}

void VulkanFrameSubmission::check_surface() const {
    if (window && (!targets.surface || !d.vk.vkCreateSwapchainKHR || !d.vk.vkGetSwapchainImagesKHR ||
                   !d.vk.vkAcquireNextImageKHR || !d.vk.vkQueuePresentKHR || !d.vk.vkDestroySwapchainKHR))
        throw std::runtime_error("The Vulkan window needs a surface and VK_KHR_swapchain.");
}

void VulkanFrameSubmission::init(int w, int h, VulkanFrameReadback& readback) {
    std::string error;
    targets.init();
    if (window) glfwGetFramebufferSize(window, &w, &h);
    if (w > 0 && h > 0)
        rebuild = !targets.resize({uint32_t(w), uint32_t(h)}, window && !glfwGetWindowAttrib(window, GLFW_VISIBLE));
    if (!window && !readback.prepare(d, targets.extent, error)) throw std::runtime_error(error);

    for (auto& frame : frames) {
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex = d.family;
        pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        check(d.vk.vkCreateCommandPool(d.device, &pool, nullptr, &frame.pool), "vkCreateCommandPool");
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = frame.pool;
        alloc.commandBufferCount = 1;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        check(d.vk.vkAllocateCommandBuffers(d.device, &alloc, &frame.command), "vkAllocateCommandBuffers");
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(d.vk.vkCreateFence(d.device, &fence, nullptr, &frame.fence), "vkCreateFence");
        if (!window) break;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(d.vk.vkCreateSemaphore(d.device, &semaphore, nullptr, &frame.acquired), "vkCreateSemaphore");
    }
}

void VulkanFrameSubmission::shutdown() {
    for (auto& frame : frames) {
        if (frame.acquired) d.vk.vkDestroySemaphore(d.device, frame.acquired, nullptr);
        if (frame.fence) d.vk.vkDestroyFence(d.device, frame.fence, nullptr);
        if (frame.pool) d.vk.vkDestroyCommandPool(d.device, frame.pool, nullptr);
    }
}

void VulkanFrameSubmission::resize_canvas(VkExtent2D size) {
    targets.resize(size);
}

bool VulkanFrameSubmission::acquire(const Display* display, VulkanUiTextures& ui) {
    const bool hidden = !glfwGetWindowAttrib(window, GLFW_VISIBLE);
    for (auto& frame : frames) retire(frame, hidden || &frame == &next());
    ui.collect(completed);
    int w = 0, h = 0;
    glfwGetFramebufferSize(window, &w, &h);
    if (w <= 0 || h <= 0) return false;
    if (rebuild || !targets.swapchain || targets.hidden != hidden || targets.requested.width != uint32_t(w) ||
        targets.requested.height != uint32_t(h)) {
        if (targets.swapchain) {
            check(d.vk.vkDeviceWaitIdle(d.device), "vkDeviceWaitIdle before swapchain replacement");
            completed = submitted;
        }
        Dispatch dispatch(display);
        rebuild = !targets.resize({uint32_t(w), uint32_t(h)}, hidden);
        if (rebuild) return false;
    }
    // Hidden and minimized surfaces need not make forward progress. Give
    // the host back its event loop if no image arrives in one tick.
    const auto result = targets.acquire(next().acquired, &image_index);
    if (result == VK_NOT_READY || result == VK_TIMEOUT) return false;
    rebuild = result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR;
    if (result == VK_ERROR_OUT_OF_DATE_KHR) return false;
    if (result != VK_SUBOPTIMAL_KHR) check(result, "vkAcquireNextImageKHR");
    return true;
}

void VulkanFrameSubmission::retire_last() {
    if (submitted != completed) retire(frames[(submitted - 1) % frames.size()], true);
}

bool VulkanFrameSubmission::poll_copy(uint64_t serial) {
    return serial <= completed || retire(frames[(serial - 1) % frames.size()], false);
}

void VulkanFrameSubmission::wait_canvas() {
    retire(next(), true);
}

void VulkanFrameSubmission::submit(VulkanUiTextures& ui, VulkanFrameReadback& readback, ImDrawData* data,
                                   bool copy, ImDrawData* page, const CanvasTarget* into) {
    if (caliper_gfx::vulkan_device_lost(*ui.backend())) check(VK_ERROR_DEVICE_LOST, "Vulkan graphics");
    auto& frame = next();
    auto cmd = frame.command;
    auto& vk = d.vk;
    const Target* acquired = window ? &targets.images[image_index] : nullptr;
    const bool via_color = !window || (copy && !page && !targets.direct_copy);
    Target borrowed;
    if (into) borrowed.framebuffer = into->framebuffer;
    const Target& target = into ? borrowed : via_color ? targets.color : *acquired;
    check(vk.vkResetCommandPool(d.device, frame.pool, 0), "vkResetCommandPool");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vk.vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = targets.pass;
    pass.renderArea.extent = into ? into->extent : targets.extent;
    const VkClearValue clear{{{0.05f, 0.05f, 0.08f, 1.0f}}};  // C1 desktop background
    pass.clearValueCount = 1;
    pass.pClearValues = &clear;
    auto render = [&](const Target& output, ImDrawData* geometry) {
        pass.framebuffer = output.framebuffer;
        vk.vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
        if (geometry) ui.draw(geometry, cmd, submitted + 1);
        vk.vkCmdEndRenderPass(cmd);
    };
    if (page) {
        targets.prepare_page();
        render(targets.color, page);
        targets.finish(cmd, targets.color, nullptr, &readback);
    }
    render(target, data);
    if (into) into->finish(cmd);
    else targets.finish(cmd, target, acquired, copy && !page ? &readback : nullptr);
    check(vk.vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
    VkSubmitInfo work{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    work.commandBufferCount = 1;
    work.pCommandBuffers = &cmd;
    const VkPipelineStageFlags wait = via_color ? VK_PIPELINE_STAGE_TRANSFER_BIT
                                                 : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    std::vector<VkSemaphore> waits, signals;
    std::vector<VkPipelineStageFlags> stages;
    std::vector<uint64_t> wait_values, signal_values;  // Vulkan ignores the values of the window's semaphores
    if (acquired) {
        waits.push_back(frame.acquired);
        stages.push_back(wait);
        wait_values.push_back(0);
        signals.push_back(acquired->present);
        signal_values.push_back(0);
    }
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    if (ui.paired()) {
        for (const auto& update : ui.take_waits()) {
            waits.push_back(update.first);
            stages.push_back(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
            wait_values.push_back(update.second);
        }
        signals.push_back(ui.frames());
        signal_values.push_back(submitted + 1);
        timeline.waitSemaphoreValueCount = uint32_t(wait_values.size());
        timeline.pWaitSemaphoreValues = wait_values.data();
        timeline.signalSemaphoreValueCount = uint32_t(signal_values.size());
        timeline.pSignalSemaphoreValues = signal_values.data();
        work.pNext = &timeline;
    }
    work.waitSemaphoreCount = uint32_t(waits.size());
    work.pWaitSemaphores = waits.data();
    work.pWaitDstStageMask = stages.data();
    work.signalSemaphoreCount = uint32_t(signals.size());
    work.pSignalSemaphores = signals.data();
    check(vk.vkResetFences(d.device, 1, &frame.fence), "vkResetFences");
    check(vk.vkQueueSubmit(d.queue, 1, &work, frame.fence), "vkQueueSubmit");
    record_submission(copy, readback);
    if (window && data && caliper_load::file) load_frame().submitted(ImGui::GetFrameCount());
}

void VulkanFrameSubmission::record_submission(bool copy, VulkanFrameReadback& readback) {
    auto& frame = next();
    frame.serial = ++submitted;
    if (copy) readback.submitted(submitted);
}

void VulkanFrameSubmission::present(VulkanFrameReadback& readback) {
    VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &targets.images[image_index].present;
    info.swapchainCount = 1;
    info.pSwapchains = &targets.swapchain;
    info.pImageIndices = &image_index;
    const auto result = d.vk.vkQueuePresentKHR(d.queue, &info);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        rebuild = true;
        // An out-of-date present never displayed this copy. Leave its
        // request armed. Swapchain replacement drains the write first.
        if (result == VK_ERROR_OUT_OF_DATE_KHR) readback.discard(submitted);
    } else {
        check(result, "vkQueuePresentKHR");
    }
}

VulkanFrameSubmission::Frame& VulkanFrameSubmission::next() {
    return frames[window ? submitted % frames.size() : 0];
}

bool VulkanFrameSubmission::retire(Frame& frame, bool wait) {
    if (frame.serial <= completed) return true;
    const auto result = wait ? d.vk.vkWaitForFences(d.device, 1, &frame.fence, VK_TRUE, UINT64_MAX)
                             : d.vk.vkGetFenceStatus(d.device, frame.fence);
    if (!wait && result == VK_NOT_READY) return false;
    check(result, wait ? "vkWaitForFences" : "vkGetFenceStatus");
    completed = frame.serial;
    return true;
}

}  // namespace caliper_host::linux_vk
