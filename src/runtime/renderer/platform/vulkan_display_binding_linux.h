// Bind a Vulkan display to the renderer thread for a draw.
// A canvas can borrow the active display. Dispatch guards the shared
// Vulkan entry points. Display startup throws if the device cannot start.
#pragma once

#include "compute/device/interop.h"
#include "compute/gfx/vulkan_device.h"

#include <memory>
#include <mutex>

struct GLFWwindow;
struct ImGuiContext;

namespace caliper_host::linux_vk {

// ImGui stores a single Vulkan texture on a shared font atlas. A canvas on
// the display thread borrows that device and queue, with its own gfx backend,
// render pass, draw buffers and ImGui descriptor pool.
class Display {
public:
    const std::shared_ptr<caliper_gfx::VulkanDevice>& device() const { return device_; }
    caliper::device::Context& context() const { return *context_; }

    void start(GLFWwindow* window, VkSurfaceKHR* surface);
    void bind() const;

private:
    // Release the graphics device before the primary context leaves this thread.
    std::unique_ptr<caliper::device::Context> context_;
    std::shared_ptr<caliper_gfx::VulkanDevice> device_;
};

// ImGui uses volk globals even though each graphics backend has a device
// table. Serialize their use across UI threads, including an independent
// canvas's device creation. Draw callbacks can reenter the texture bridge.
class Dispatch {
public:
    explicit Dispatch(const Display* display = nullptr);
    ~Dispatch();

    std::shared_ptr<Display> active() const { return active_display.lock(); }

    void publish(const std::shared_ptr<Display>& display, bool window);
    void forget_window(const std::shared_ptr<Display>& display);
    void forget_active() { active_display.reset(); }

private:
    static thread_local std::weak_ptr<Display> active_display;
    static std::recursive_mutex dispatch_mutex;
    static std::weak_ptr<Display> window_display;
    static thread_local const Display* current;
    std::lock_guard<std::recursive_mutex> lock{dispatch_mutex};
    const Display* previous = current;
};

// Private UI pieces can request a descriptor while their own ImGui context
// is current. Allocate it from the renderer that will replay the commands.
class Context {
public:
    explicit Context(ImGuiContext* next);
    ~Context();

private:
    ImGuiContext* saved;
};

}  // namespace caliper_host::linux_vk
