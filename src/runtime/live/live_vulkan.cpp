// The display thread owns the queue and the stream. Each view can submit one
// replacement while its current frame remains available for draw and hover.
#include "runtime/live/slot_view.h"
#include "runtime/renderer/linux_vulkan.h"

namespace caliper_host {
namespace {
using namespace caliper_live;

struct VulkanView final : SlotView {
    LinuxVulkanRenderer& host;
    VulkanSlotRenderer& renderer;
    void* stream;
    CaliperDeviceKind device;
    std::shared_ptr<VulkanSlotFrame> current, next;
    std::unique_ptr<Read> read;
    Snapshot pending;

    VulkanView(LinuxVulkanRenderer& host, VulkanSlotRenderer& renderer, void* stream, CaliperDeviceKind device)
        : host(host), renderer(renderer), stream(stream), device(device) {}

    ReadStatus take(const std::shared_ptr<Source>& source, uint64_t key, uint64_t seq,
                    uint32_t kind, Snapshot& snapshot, std::string& error) override {
        if (kind == CALIPER_LIVE_KIND_HEATMAP || kind == CALIPER_LIVE_KIND_IMAGE) {
            if (!next) {
                next = renderer.read(source, key, stream, current.get(), false, error);
                if (!next) {
                    // A pending UI fence can hold the old image after replacement.
                    if (error == kClaimsBusy) error.clear();
                    return error.empty() ? ReadStatus::Pending : ReadStatus::Failed;
                }
            }
            auto state = next->poll(error);
            if (state == ReadStatus::Complete && (!next->texture() || !next->payload())) {
                error = "The Vulkan slot has no completed texture.";
                state = ReadStatus::Failed;
            }
            if (state == ReadStatus::Failed) next.reset();
            if (state != ReadStatus::Complete) return state;
            snapshot = next->slot().snapshot;
            image = std::make_shared<SlotImage>();
            image->device = device;
            image->path = "vulkan-host";
            image->payload = next->payload();
            image->sample = [frame = next, sink = &host] {
                return sink->sample(frame->texture(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, frame);
            };
            image->pixels = [frame = next](std::string& why) {
                return frame->read_pixels(why) ? frame->pixels() : nullptr;
            };
            return state;
        }
        // Typed views upload the host-visible spans before finish releases the claim.
        if (!read) {
            read = source->read_slot(key, seq, stream, [this](const StreamSlot& slot, void*) {
                pending = slot.snapshot;
                pending.map = nullptr;
                return true;
            }, &error);
            if (!read) return error.empty() ? ReadStatus::Pending : ReadStatus::Failed;
        }
        const auto state = read->poll();
        if (state == ReadStatus::Complete) snapshot = pending;
        if (state == ReadStatus::Failed) {
            error = "The device could not complete the live slot read.";
            read.reset();
        }
        return state;
    }

    void finish(bool adopted) override {
        if (adopted && next) current = std::move(next);
        else next.reset();
        image.reset();
        read.reset();
    }
};

struct VulkanSource final : SlotSource {
    LinuxVulkanRenderer& host;
    VulkanSlotRenderer* renderer = nullptr;
    caliper::device::DeviceAdapter* adapter = nullptr;
    std::shared_ptr<void> stream;

    explicit VulkanSource(LinuxVulkanRenderer& host) : host(host) {}

    std::unique_ptr<Source> open(const std::string& session, const std::string& path,
                                 std::string& error, OpenFail& fail) override {
        auto source = open_stream_source(session, path, &error, &fail);
        if (!source) return {};
        renderer = host.slots(error);
        if (!renderer) return {};
        adapter = caliper::device::stream_adapter();
        if (!adapter) {
            error = "No device adapter can read shared slots.";
            return {};
        }
        stream = adapter->create_stream(error);
        if (!stream) return {};
        return source;
    }

    std::unique_ptr<SlotView> view() override {
        return std::make_unique<VulkanView>(host, *renderer, stream.get(), adapter->kind());
    }
};
}  // namespace

std::shared_ptr<caliper_live::SlotSource> LinuxVulkanRenderer::slot_source() {
    return std::make_shared<VulkanSource>(*this);
}
}  // namespace caliper_host
