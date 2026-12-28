// Track the state and failure of a window capture on the frame thread.
// The renderer owns the request. A poll consumes the result once.
// The caller can still read the reason after a failed poll.
#pragma once

#include "runtime/renderer/host_renderer.h"

#include <string>
#include <string_view>

namespace caliper_host::linux_vk {

class VulkanCaptureRequest {
public:
    using State = HostRenderer::WindowCapture;

    bool idle() const { return state_ == State::None; }
    bool pending() const { return state_ == State::Pending; }
    const std::string& failure() const { return failure_; }

    void reset();
    void begin(const std::string& renderer_failure);
    void fail_pending(std::string_view reason);
    State take_failure();
    State finish(bool has_destination);

private:
    State state_ = State::None;
    std::string failure_;
};

}  // namespace caliper_host::linux_vk
