// Restore the enclosing display and ImGui context after each scoped call.
#include "runtime/renderer/platform/vulkan_display_binding_linux.h"

#include "compute/device/device_adapter.h"
#include "runtime/renderer/vulkan_display.h"

#include <imgui.h>
#include <stdexcept>
#include <string>

namespace caliper_host::linux_vk {

thread_local std::weak_ptr<Display> Dispatch::active_display;
std::recursive_mutex Dispatch::dispatch_mutex;
std::weak_ptr<Display> Dispatch::window_display;
thread_local const Display* Dispatch::current = nullptr;

void Display::start(GLFWwindow* window, VkSurfaceKHR* surface) {
    std::string error;
    auto* adapter = caliper::device::select(caliper::device::Export::Stream, error);
    if (!adapter) throw std::runtime_error(error);
    if (!adapter->capabilities(0).registered_storage)
        throw std::runtime_error("The display requires registered shared storage.");
    context_ = adapter->activate(0, error);  // the display uses the framework default
    if (!context_) throw std::runtime_error(error);
    device_ = make_vulkan_display(window, context_->uuid, surface, &error);
    if (!device_) throw std::runtime_error(error);
    // Reload even if a previous device had the same handle value.
    volkLoadDevice(device_->device);
}

void Display::bind() const {
    if (volkGetLoadedInstance() != device_->instance) volkLoadInstanceOnly(device_->instance);
    if (volkGetLoadedDevice() != device_->device) volkLoadDevice(device_->device);
}

Dispatch::Dispatch(const Display* display) {
    current = display;
    if (display) display->bind();
}

Dispatch::~Dispatch() {
    current = previous;
    if (previous) previous->bind();
    else if (auto window = window_display.lock()) window->bind();
}

void Dispatch::publish(const std::shared_ptr<Display>& display, bool window) {
    active_display = display;
    if (window) window_display = display;
}

void Dispatch::forget_window(const std::shared_ptr<Display>& display) {
    if (window_display.lock() == display) window_display.reset();
}

Context::Context(ImGuiContext* next) : saved(ImGui::GetCurrentContext()) {
    ImGui::SetCurrentContext(next);
}

Context::~Context() { ImGui::SetCurrentContext(saved); }

}  // namespace caliper_host::linux_vk
