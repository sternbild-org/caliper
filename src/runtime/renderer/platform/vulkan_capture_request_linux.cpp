// Retain a capture failure until a new request or a renderer reset.
#include "runtime/renderer/platform/vulkan_capture_request_linux.h"

#include <utility>

namespace caliper_host::linux_vk {

void VulkanCaptureRequest::reset() {
    failure_.clear();
    state_ = State::None;
}

void VulkanCaptureRequest::begin(const std::string& renderer_failure) {
    failure_ = renderer_failure;
    state_ = failure_.empty() ? State::Pending : State::Failed;
}

void VulkanCaptureRequest::fail_pending(std::string_view reason) {
    if (!pending()) return;
    state_ = State::Failed;
    failure_ = reason;
}

VulkanCaptureRequest::State VulkanCaptureRequest::take_failure() {
    return std::exchange(state_, State::None);
}

VulkanCaptureRequest::State VulkanCaptureRequest::finish(bool has_destination) {
    state_ = State::None;
    if (!has_destination) {
        failure_ = "The window readback has no destination or mapped buffer.";
        return State::Failed;
    }
    return State::Ready;
}

}  // namespace caliper_host::linux_vk
