// Keep the numbered window copy apart from a simultaneous page capture.
#include "runtime/renderer/platform/vulkan_pen_trace_linux.h"

#include "protocol/base/load_log.h"

#include <cstdio>
#include <utility>

namespace caliper_host::linux_vk {

VulkanPenTrace::VulkanPenTrace() : writer_([this] { write_images(); }) {}

VulkanPenTrace::~VulkanPenTrace() { close(); }

void VulkanPenTrace::close() {
    if (!writer_.joinable()) return;
    {
        std::lock_guard lock(mutex_);
        closing_ = true;
    }
    ready_.notify_one();
    writer_.join();
}

const VulkanFrameReadback* VulkanPenTrace::prepare(Request request, uint64_t serial,
                                                   caliper_gfx::VulkanDevice& device, const Targets& targets,
                                                   const VulkanFrameReadback* window) {
    // The renderer retires the previous use of this slot before acquisition.
    auto& slot = slots_[(serial - 1) % slots_.size()];
    if (!window) {
        std::string error;
        if (!slot.storage.prepare(device, targets.extent, error)) {
            std::fprintf(stderr, "[vulkan] cannot copy pen frame %llu: %s\n",
                         static_cast<unsigned long long>(request.frame), error.c_str());
            return nullptr;
        }
        window = &slot.storage;
    }
    slot.image = {std::move(request), targets.format, targets.extent, {}};
    slot.serial = serial;
    slot.source = window;
    return window;
}

void VulkanPenTrace::complete(uint64_t serial) {
    for (auto& slot : slots_) {
        if (!slot.source || slot.serial > serial) continue;
        auto& image = slot.image;
        const int row = int(image.size.width) * 4;
        image.pixels.resize(size_t(row) * image.size.height);
        slot.source->copy_canvas(image.pixels.data(), row);
        slot.source = nullptr;
        {
            std::lock_guard lock(mutex_);
            writes_.push(std::move(image));
        }
        ready_.notify_one();
    }
}

void VulkanPenTrace::write_images() {
    for (;;) {
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [this] { return closing_ || !writes_.empty(); });
        if (writes_.empty()) return;
        auto image = std::move(writes_.front());
        writes_.pop();
        lock.unlock();

        const auto frame = std::to_string(image.request.frame);
        const auto start = caliper_load::file ? caliper_load::now() : 0;
        auto& bytes = image.pixels;
        if (image.format == VK_FORMAT_R8G8B8A8_UNORM)
            for (size_t i = 0; i < bytes.size(); i += 4) std::swap(bytes[i], bytes[i + 2]);
        auto* out = std::fopen(image.request.path.c_str(), "wbx");
        const bool wrote = out && std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size();
        const bool closed = out && std::fclose(out) == 0;
        if (!wrote || !closed) std::fprintf(stderr, "[vulkan] cannot save pen frame %s\n", frame.c_str());
        else if (start) caliper_load::record("pen.readback", frame, start, caliper_load::now());
    }
}

}  // namespace caliper_host::linux_vk
