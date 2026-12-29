// The sprite case tests native rasterization. The view itself draws triangles, and its
// Vulkan device does not enable largePoints. Use a separate queue on the same physical GPU.
#include "support/gfx/point_sprites.h"

#include "compute/device/device_adapter.h"
#include "compute/device/storage.h"

#include <doctest/doctest.h>
#include <vulkan/vulkan_raii.hpp>

#include <algorithm>
#include <cstring>
#include <memory>

namespace picture_test {
namespace {

// Vulkan 1.1 SPIR-V for the same two functions as the Metal probe.
// Vertex input at location 0 is vec4 a. gl_Position = vec4(a.xy, 0.5, 1.0) and gl_PointSize = a.z.
// The fragment writes vec4(1.0) at location 0. The negative viewport height preserves the Metal y axis.
constexpr uint32_t vertex[] = {
    0x07230203, 0x00010300, 0x00070000, 0x00000014, 0x00000000, 0x00020011, 0x00000001, 0x0003000e,
    0x00000000, 0x00000001, 0x0008000f, 0x00000000, 0x00000001, 0x6e69616d, 0x00000000, 0x00000002,
    0x00000003, 0x00000004, 0x00040047, 0x00000002, 0x0000001e, 0x00000000, 0x00040047, 0x00000003,
    0x0000000b, 0x00000000, 0x00040047, 0x00000004, 0x0000000b, 0x00000001, 0x00020013, 0x00000005,
    0x00030021, 0x00000006, 0x00000005, 0x00030016, 0x00000007, 0x00000020, 0x00040017, 0x00000008,
    0x00000007, 0x00000004, 0x00040020, 0x00000009, 0x00000001, 0x00000008, 0x00040020, 0x0000000a,
    0x00000003, 0x00000008, 0x00040020, 0x0000000b, 0x00000003, 0x00000007, 0x0004003b, 0x00000009,
    0x00000002, 0x00000001, 0x0004003b, 0x0000000a, 0x00000003, 0x00000003, 0x0004003b, 0x0000000b,
    0x00000004, 0x00000003, 0x0004002b, 0x00000007, 0x0000000c, 0x3f000000, 0x0004002b, 0x00000007,
    0x0000000d, 0x3f800000, 0x00050036, 0x00000005, 0x00000001, 0x00000000, 0x00000006, 0x000200f8,
    0x0000000e, 0x0004003d, 0x00000008, 0x0000000f, 0x00000002, 0x00050051, 0x00000007, 0x00000010,
    0x0000000f, 0x00000000, 0x00050051, 0x00000007, 0x00000011, 0x0000000f, 0x00000001, 0x00050051,
    0x00000007, 0x00000012, 0x0000000f, 0x00000002, 0x00070050, 0x00000008, 0x00000013, 0x00000010,
    0x00000011, 0x0000000c, 0x0000000d, 0x0003003e, 0x00000003, 0x00000013, 0x0003003e, 0x00000004,
    0x00000012, 0x000100fd, 0x00010038,
};
constexpr uint32_t fragment[] = {
    0x07230203, 0x00010300, 0x00070000, 0x0000000b, 0x00000000, 0x00020011, 0x00000001, 0x0003000e,
    0x00000000, 0x00000001, 0x0006000f, 0x00000004, 0x00000001, 0x6e69616d, 0x00000000, 0x00000002,
    0x00030010, 0x00000001, 0x00000007, 0x00040047, 0x00000002, 0x0000001e, 0x00000000, 0x00020013,
    0x00000003, 0x00030021, 0x00000004, 0x00000003, 0x00030016, 0x00000005, 0x00000020, 0x00040017,
    0x00000006, 0x00000005, 0x00000004, 0x00040020, 0x00000007, 0x00000003, 0x00000006, 0x0004003b,
    0x00000007, 0x00000002, 0x00000003, 0x0004002b, 0x00000005, 0x00000008, 0x3f800000, 0x0007002c,
    0x00000006, 0x00000009, 0x00000008, 0x00000008, 0x00000008, 0x00000008, 0x00050036, 0x00000003,
    0x00000001, 0x00000000, 0x00000004, 0x000200f8, 0x0000000a, 0x0003003e, 0x00000002, 0x00000009,
    0x000100fd, 0x00010038,
};

vk::raii::PhysicalDevice matched_gpu(const vk::raii::Instance& instance) {
    std::string reason;
    auto* adapter = caliper::device::find(CALIPER_DEV_CUDA);
    REQUIRE(adapter != nullptr);
    auto storage = adapter->open_storage(0, reason);
    REQUIRE_MESSAGE(storage != nullptr, reason);
    const auto uuid = storage->uuid();
    REQUIRE_MESSAGE(storage->close(&reason), reason);
    for (auto& gpu : instance.enumeratePhysicalDevices()) {
        const auto info = gpu.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceIDProperties>();
        const auto& id = info.get<vk::PhysicalDeviceIDProperties>().deviceUUID;
        if (std::equal(uuid.begin(), uuid.end(), id.begin())) return std::move(gpu);
    }
    throw std::runtime_error("No Vulkan device matches the CUDA adapter.");
}

struct Sprites {
    vk::raii::Context context;
    vk::ApplicationInfo app{"point sprites", 0, nullptr, 0, VK_API_VERSION_1_1};
    vk::raii::Instance instance{context, vk::InstanceCreateInfo({}, &app)};
    vk::raii::PhysicalDevice gpu = matched_gpu(instance);
    vk::raii::Device device{nullptr};
    vk::raii::Queue queue{nullptr};
    vk::raii::CommandPool pool{nullptr};
    vk::raii::RenderPass pass{nullptr};
    vk::raii::PipelineLayout layout{nullptr};
    vk::raii::Pipeline pipeline{nullptr};
    vk::Extent2D extent;

    vk::raii::DeviceMemory memory(vk::MemoryRequirements req, vk::MemoryPropertyFlags flags) const {
        const auto props = gpu.getMemoryProperties();
        for (uint32_t i = 0; i < props.memoryTypeCount; ++i)
            if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags)
                return device.allocateMemory({req.size, i});
        throw std::runtime_error("No suitable Vulkan memory type for the sprite test.");
    }

    explicit Sprites(uint32_t side) : extent(side, side) {
        const auto families = gpu.getQueueFamilyProperties();
        const auto graphics = std::find_if(families.begin(), families.end(), [](const auto& f) {
            return bool(f.queueFlags & vk::QueueFlagBits::eGraphics);
        });
        REQUIRE(graphics != families.end());
        const uint32_t family = uint32_t(graphics - families.begin());
        const float priority = 1;
        const vk::DeviceQueueCreateInfo q({}, family, 1, &priority);
        vk::PhysicalDeviceFeatures features;
        features.largePoints = true;
        device = gpu.createDevice(vk::DeviceCreateInfo({}, q).setPEnabledFeatures(&features));
        queue = device.getQueue(family, 0);
        pool = device.createCommandPool({{}, family});

        vk::AttachmentDescription color({}, vk::Format::eR8G8B8A8Unorm, vk::SampleCountFlagBits::e1,
            vk::AttachmentLoadOp::eClear, vk::AttachmentStoreOp::eStore);
        color.finalLayout = vk::ImageLayout::eTransferSrcOptimal;
        const vk::AttachmentReference ref(0, vk::ImageLayout::eColorAttachmentOptimal);
        const vk::SubpassDescription subpass({}, vk::PipelineBindPoint::eGraphics, {}, ref);
        const vk::SubpassDependency copy(0, VK_SUBPASS_EXTERNAL, vk::PipelineStageFlagBits::eColorAttachmentOutput,
            vk::PipelineStageFlagBits::eTransfer, vk::AccessFlagBits::eColorAttachmentWrite, vk::AccessFlagBits::eTransferRead);
        pass = device.createRenderPass({{}, color, subpass, copy});
        layout = device.createPipelineLayout({});
        const auto vs = device.createShaderModule({{}, sizeof(vertex), vertex});
        const auto fs = device.createShaderModule({{}, sizeof(fragment), fragment});
        const vk::PipelineShaderStageCreateInfo stages[] = {
            {{}, vk::ShaderStageFlagBits::eVertex, *vs, "main"}, {{}, vk::ShaderStageFlagBits::eFragment, *fs, "main"}};
        const vk::VertexInputBindingDescription binding(0, sizeof(float) * 4);
        const vk::VertexInputAttributeDescription attribute(0, 0, vk::Format::eR32G32B32A32Sfloat);
        const vk::PipelineVertexInputStateCreateInfo input({}, binding, attribute);
        const vk::PipelineInputAssemblyStateCreateInfo assembly({}, vk::PrimitiveTopology::ePointList);
        const vk::Viewport viewport(0, float(side), float(side), -float(side), 0, 1);
        const vk::Rect2D rect({}, extent);
        const vk::PipelineViewportStateCreateInfo view({}, viewport, rect);
        vk::PipelineRasterizationStateCreateInfo raster;
        raster.lineWidth = 1;
        const vk::PipelineMultisampleStateCreateInfo samples;
        vk::PipelineColorBlendAttachmentState write;
        write.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                               vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
        const vk::PipelineColorBlendStateCreateInfo blend({}, false, vk::LogicOp::eCopy, write);
        pipeline = device.createGraphicsPipeline(nullptr, vk::GraphicsPipelineCreateInfo(
            {}, stages, &input, &assembly, nullptr, &view, &raster, &samples, nullptr, &blend, nullptr, *layout, *pass));
    }

    void draw(const std::vector<float>& vertices, std::vector<uint8_t>& rgba) {
        const auto host = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
        vk::raii::DeviceMemory in{nullptr}, out{nullptr}, pixels{nullptr};
        const auto bytes = vertices.size() * sizeof(float);
        const auto vb = device.createBuffer({{}, bytes, vk::BufferUsageFlagBits::eVertexBuffer});
        const auto rb = device.createBuffer({{}, rgba.size(), vk::BufferUsageFlagBits::eTransferDst});
        in = memory(vb.getMemoryRequirements(), host);
        out = memory(rb.getMemoryRequirements(), host);
        vb.bindMemory(*in, 0);
        rb.bindMemory(*out, 0);
        std::memcpy(in.mapMemory(0, bytes), vertices.data(), bytes);
        in.unmapMemory();
        const vk::Extent3D size(extent.width, extent.height, 1);
        const auto format = vk::Format::eR8G8B8A8Unorm;
        const auto image = device.createImage({{}, vk::ImageType::e2D, format, size, 1, 1, vk::SampleCountFlagBits::e1,
            vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc});
        pixels = memory(image.getMemoryRequirements(), vk::MemoryPropertyFlagBits::eDeviceLocal);
        image.bindMemory(*pixels, 0);
        const auto view = device.createImageView({{}, *image, vk::ImageViewType::e2D, format, {},
                                                 {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}});
        const auto fb = device.createFramebuffer({{}, *pass, *view, extent.width, extent.height, 1});
        auto cmds = device.allocateCommandBuffers({*pool, vk::CommandBufferLevel::ePrimary, 1});
        const auto& cmd = cmds.front();
        cmd.begin({vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
        const vk::ClearValue black(vk::ClearColorValue(std::array<float, 4>{}));
        cmd.beginRenderPass({*pass, *fb, {{}, extent}, black}, vk::SubpassContents::eInline);
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
        cmd.bindVertexBuffers(0, *vb, vk::DeviceSize(0));
        cmd.draw(uint32_t(vertices.size() / 4), 1, 0, 0);
        cmd.endRenderPass();
        const vk::BufferImageCopy region(0, 0, 0, {vk::ImageAspectFlagBits::eColor, 0, 0, 1}, {}, size);
        cmd.copyImageToBuffer(*image, vk::ImageLayout::eTransferSrcOptimal, *rb, region);
        cmd.end();
        queue.submit(vk::SubmitInfo{}.setCommandBuffers(*cmd));
        queue.waitIdle();
        std::memcpy(rgba.data(), out.mapMemory(0, rgba.size()), rgba.size());
        out.unmapMemory();
    }
};

}  // namespace

DrawSprites point_sprites(uint32_t side) {
    return [sprites = std::make_shared<Sprites>(side)](const auto& vertices, auto& rgba) {
        sprites->draw(vertices, rgba);
    };
}

}  // namespace picture_test
