// The Linux surface transport of the instrument host process
// (src/runtime/instrument_process/platform/shared_surface_linux.h) and the parent watch of
// caliper-instrument-host. Each case waits for its event and has no deadline.
#include <doctest/doctest.h>

#include <caliper/embed.h>
#include <caliper/services/ui_v1.h>

#include "compute/gfx/vulkan_surface.h"
#include "runtime/instrument_process/service_proxy.h"
#include "runtime/instrument_process/platform/shared_surface_linux.h"
#include "compute/device/cuda/cuda_storage.h"
#include "runtime/renderer/linux_vulkan.h"
#include "runtime/renderer/linux_vulkan_targets.h"
#include "runtime/tensor_bridge/tensor_bridge.h"
#include "../support/fixtures/device_tensor/device_tensor_view.h"
#include "../support/gfx/held_stream.h"
#include "../support/test_temp.h"

#include <backends/imgui_impl_vulkan.h>
#include <imgui.h>

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <ios>
#include <memory>
#include <spawn.h>
#include <string>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

extern char** environ;

namespace {
namespace fs = std::filesystem;
namespace gfx = caliper_gfx;
using namespace caliper_surface;

struct Fd {
    int fd = -1;
    Fd() = default;
    explicit Fd(int value) : fd(value) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { reset(); }
    void reset() {
        if (fd >= 0) close(fd);
        fd = -1;
    }
};

size_t open_descriptors() {
    size_t count = 0;
    for ([[maybe_unused]] const auto& entry : fs::directory_iterator("/proc/self/fd")) ++count;
    return count;
}

auto process_test_core(const fs::path& data) {
    fs::create_directories(data / "app");
    CaliperCoreDesc desc{};
    desc.struct_size = sizeof(desc);
    desc.renderer = CALIPER_RENDERER_DEFAULT;
    const auto data_dir = (data / "app").string();
    desc.data_dir = data_dir.c_str();
    std::unique_ptr<CaliperCore, decltype(&caliper_core_shutdown)> core(caliper_core_create(&desc),
                                                                      caliper_core_shutdown);
    REQUIRE(core);
    return core;
}

DeviceIds process_test_device_ids() {
    std::string error;
    auto storage = caliper_producer_linux::CudaStorage::create(0, &error);
    INFO(error);
    REQUIRE(storage);
    DeviceIds ids{};
    {
        gfx::VulkanSurface offscreen;
        auto device = gfx::make_vulkan_device(storage->uuid(), &error, false, &offscreen);
        REQUIRE(device);
        REQUIRE(device_ids(*device, ids));
    }
    REQUIRE(storage->close(&error));
    return ids;
}

// Reads one whole reply as the app session does, with its descriptor or -1.
Reply receive(int socket, DescriptorReader& reader, int& fd) {
    Reply reply{};
    auto* bytes = reinterpret_cast<char*>(&reply);
    size_t received = 0;
    while (received < sizeof(reply)) {
        const auto n = reader.receive(socket, bytes + received, sizeof(reply) - received);
        REQUIRE(n > 0);
        received += static_cast<size_t>(n);
    }
    REQUIRE(reader.take(fd));
    return reply;
}

// The instrument host with one instrument, as the app starts it.
struct InstrumentProcess {
    pid_t pid = -1;
    Fd socket;
    std::unique_ptr<service::Server> server;

    InstrumentProcess(const fs::path& data, const std::string& manifest, const std::string& id) {
        const DeviceIds ids = process_test_device_ids();
        int frames[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, frames) == 0);
        socket.fd = frames[0];
        Fd child_socket(frames[1]);
        server = service::Server::start(socket.fd, id);
        REQUIRE(server);
        const std::string host = CALIPER_TEST_INSTRUMENT_HOST;
        std::vector<std::string> args{host, std::to_string(getpid()), format_ids(ids), manifest, id, data.string()};
        std::vector<char*> argv;
        for (auto& arg : args) argv.push_back(arg.data());
        argv.push_back(nullptr);
        posix_spawn_file_actions_t actions;
        REQUIRE(posix_spawn_file_actions_init(&actions) == 0);
        const int duplicated = posix_spawn_file_actions_adddup2(&actions, child_socket.fd, STDIN_FILENO);
        const int spawned = duplicated == 0 ? posix_spawn(&pid, host.c_str(), &actions, nullptr, argv.data(), environ)
                                            : duplicated;
        posix_spawn_file_actions_destroy(&actions);
        REQUIRE(spawned == 0);
    }
    ~InstrumentProcess() {
        server.reset();
        socket.reset();  // the child ends when its socket closes
        int status = 0;
        if (pid > 0) reap(status);
    }

    bool reap(int& status) {
        pid_t result;
        do { result = waitpid(pid, &status, 0); } while (result < 0 && errno == EINTR);
        if (result != pid) return false;
        pid = -1;
        return true;
    }
};

// The device of the desktop renderer without a window, with validation.
std::shared_ptr<gfx::VulkanDevice> b2_device(const std::array<uint8_t, VK_UUID_SIZE>& uuid) {
    std::string error;
    gfx::VulkanSurface offscreen;
    auto device = gfx::make_vulkan_device(uuid, &error, true, &offscreen);
    INFO(error);
    REQUIRE(device);
    REQUIRE(device->external_fd);
    return device;
}

// The app side: ImGui samples the imported slot with the renderer's backend
// and pass (linux_vulkan.cpp), and the pass result goes to a host buffer.
class Sampler {
public:
    explicit Sampler(std::shared_ptr<gfx::VulkanDevice> device) : d_(std::move(device)), targets_(*d_) {
        bind();
        context_ = ImGui::CreateContext();
        ImGui::SetCurrentContext(context_);
        ImGui::GetIO().Fonts->AddFontDefault();
        targets_.init();
        ImGui_ImplVulkan_InitInfo info{};
        info.ApiVersion = VK_API_VERSION_1_1;
        info.Instance = d_->instance;
        info.PhysicalDevice = d_->physical;
        info.Device = d_->device;
        info.QueueFamily = d_->family;
        info.Queue = d_->queue;
        info.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE + 1;
        info.MinImageCount = caliper_host::linux_vk::kMinImageCount;
        info.ImageCount = caliper_host::linux_vk::kMaxFramesInFlight;
        info.PipelineInfoMain.RenderPass = targets_.pass;
        info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
        REQUIRE(ImGui_ImplVulkan_Init(&info));
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex = d_->family;
        REQUIRE(d_->vk.vkCreateCommandPool(d_->device, &pool, nullptr, &pool_) == VK_SUCCESS);
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = pool_;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        REQUIRE(d_->vk.vkAllocateCommandBuffers(d_->device, &alloc, &cmd_) == VK_SUCCESS);
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        REQUIRE(d_->vk.vkCreateFence(d_->device, &fence, nullptr, &fence_) == VK_SUCCESS);
    }

    ~Sampler() {
        bind();
        ImGui::SetCurrentContext(context_);
        d_->vk.vkDeviceWaitIdle(d_->device);
        d_->vk.vkDestroyFence(d_->device, fence_, nullptr);
        d_->vk.vkDestroyCommandPool(d_->device, pool_, nullptr);
        ImGui_ImplVulkan_Shutdown();
        ImGui::DestroyContext(context_);
        ImGui::SetCurrentContext(outer_);
    }

    // Each pixel of the slot as RGBA8, read after the acquire on the same queue.
    std::vector<uint32_t> read(const SlotImage& slot) {
        bind();
        ImGui::SetCurrentContext(context_);
        const auto extent = slot.extent;
        if (targets_.extent.width != extent.width || targets_.extent.height != extent.height) {
            targets_.resize(extent);
            // As Readback::prepare in linux_vulkan.cpp.
            const VkDeviceSize needed = VkDeviceSize(extent.width) * extent.height * 4;
            std::string error;
            INFO(error);
            if (readback_.size < needed)
                REQUIRE(d_->allocate(readback_, needed, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &error));
        }
        auto& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(extent.width), float(extent.height));
        io.DeltaTime = 1.0f / 60.0f;
        const auto set = ImGui_ImplVulkan_AddTexture(slot.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        REQUIRE(set != VK_NULL_HANDLE);
        ImGui_ImplVulkan_NewFrame();
        ImGui::NewFrame();
        ImGui::GetBackgroundDrawList()->AddImage(reinterpret_cast<ImTextureID>(set), ImVec2(0, 0), io.DisplaySize);
        ImGui::Render();
        const auto& vk = d_->vk;
        REQUIRE(vk.vkResetCommandPool(d_->device, pool_, 0) == VK_SUCCESS);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        REQUIRE(vk.vkBeginCommandBuffer(cmd_, &begin) == VK_SUCCESS);
        VkClearValue clear{};
        VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        pass.renderPass = targets_.pass;
        pass.framebuffer = targets_.color.framebuffer;
        pass.renderArea.extent = targets_.extent;
        pass.clearValueCount = 1;
        pass.pClearValues = &clear;
        vk.vkCmdBeginRenderPass(cmd_, &pass, VK_SUBPASS_CONTENTS_INLINE);
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd_);
        vk.vkCmdEndRenderPass(cmd_);
        targets_.finish(cmd_, targets_.color, nullptr, readback_.buffer);
        REQUIRE(vk.vkEndCommandBuffer(cmd_) == VK_SUCCESS);
        VkSubmitInfo work{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        work.commandBufferCount = 1;
        work.pCommandBuffers = &cmd_;
        REQUIRE(vk.vkResetFences(d_->device, 1, &fence_) == VK_SUCCESS);
        REQUIRE(vk.vkQueueSubmit(d_->queue, 1, &work, fence_) == VK_SUCCESS);
        REQUIRE(vk.vkWaitForFences(d_->device, 1, &fence_, VK_TRUE, UINT64_MAX) == VK_SUCCESS);
        ImGui_ImplVulkan_RemoveTexture(set);
        std::vector<uint32_t> pixels(size_t(extent.width) * extent.height);
        std::memcpy(pixels.data(), readback_.mapped, pixels.size() * 4);
        return pixels;
    }

private:
    // The ImGui backend and Targets use volk globals, as in Display::bind().
    void bind() const {
        volkLoadInstanceOnly(d_->instance);
        volkLoadDevice(d_->device);
    }

    std::shared_ptr<gfx::VulkanDevice> d_;
    caliper_host::linux_vk::Targets targets_;
    ImGuiContext* outer_ = ImGui::GetCurrentContext();  // the app core of the process cases ends with its own context
    ImGuiContext* context_ = nullptr;
    gfx::VulkanBuffer readback_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
};

// Colors with exact 8-bit values, thus the sampled pixels match the clear.
constexpr VkClearColorValue kFirst{{51 / 255.0f, 102 / 255.0f, 153 / 255.0f, 1.0f}};
constexpr VkClearColorValue kSecond{{204 / 255.0f, 0.0f, 85 / 255.0f, 1.0f}};
constexpr VkClearColorValue kThird{{0.0f, 1.0f, 17 / 255.0f, 1.0f}};

uint32_t rgba8(const VkClearColorValue& color) {
    uint32_t packed = 0;
    for (int i = 0; i < 4; ++i)
        packed |= uint32_t(color.float32[i] * 255.0f + 0.5f) << (8 * i);
    return packed;
}

void check_pixels(const std::vector<uint32_t>& pixels, const std::vector<uint32_t>& expected) {
    REQUIRE(pixels.size() == expected.size());
    size_t wrong = 0;
    for (size_t i = 0; i < pixels.size(); ++i) wrong += pixels[i] != expected[i];
    INFO("expected " << std::hex << expected.front() << ", first pixel " << pixels.front());
    CHECK(wrong == 0);
}

void check_pixels(const std::vector<uint32_t>& pixels, const VkClearColorValue& color) {
    check_pixels(pixels, std::vector<uint32_t>(pixels.size(), rgba8(color)));
}

// The child side: the canvas renderer of the instrument host draws into a slot.
struct SlotCanvas {
    ImGuiContext* saved = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    std::unique_ptr<caliper_host::HostRenderer> renderer = caliper_host::make_vulkan_renderer();
    caliper_host::LinuxVulkanRenderer& vulkan = dynamic_cast<caliper_host::LinuxVulkanRenderer&>(*renderer);

    SlotCanvas() {
        ImGui::SetCurrentContext(context);
        ImGui::GetIO().IniFilename = nullptr;
        INFO(renderer->start_error());
        REQUIRE(renderer->canvas_init(nullptr, caliper_host::HostRenderer::CANVAS_OFFSCREEN, 1, 1));
    }
    SlotCanvas(const SlotCanvas&) = delete;
    ~SlotCanvas() {
        ImGui::SetCurrentContext(context);
        renderer->canvas_shutdown();
        renderer.reset();
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(saved);
    }

    std::unique_ptr<SlotImage> slot(VkExtent2D extent) {
        std::string error;
        auto out = create_slot(vulkan.device(), extent, vulkan.canvas_pass(), &error);
        INFO(error);
        REQUIRE(out);
        return out;
    }
    // `paint` fills the draw list. `recorded` runs after the last command and before the submission.
    template <class Paint> void draw(const SlotImage& slot, Paint paint, const std::function<void()>& recorded = {}) {
        ImGui::SetCurrentContext(context);
        auto& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(slot.extent.width), float(slot.extent.height));
        io.DeltaTime = 1.0f / 60.0f;
        renderer->canvas_new_frame();
        paint(*ImGui::GetBackgroundDrawList(), io.DisplaySize);
        std::string error;
        const auto finish = [&](VkCommandBuffer command) {
            release_slot(slot, command);
            if (recorded) recorded();
        };
        const bool drawn = vulkan.canvas_render_to({slot.framebuffer, slot.extent, finish}, error);
        INFO(error);
        REQUIRE(drawn);
    }
    void draw(const SlotImage& slot, const VkClearColorValue& color) {
        draw(slot, [&](ImDrawList& list, ImVec2 size) { list.AddRectFilled({0, 0}, size, rgba8(color)); });
    }
};

void wait_acquired(SlotReader& reader) {
    VkResult status;
    while ((status = reader.status()) == VK_NOT_READY) {}
    REQUIRE(status == VK_SUCCESS);
}

} // namespace

TEST_CASE("linux renderer: a pass waits one tick of 60 Hz for the image of its window") {
    static std::vector<uint64_t> waits;
    waits.clear();
    gfx::VulkanDevice device;
    device.vk.vkAcquireNextImageKHR = [](VkDevice, VkSwapchainKHR, uint64_t timeout, VkSemaphore, VkFence, uint32_t*) {
        waits.push_back(timeout);
        return VK_TIMEOUT;
    };
    const caliper_host::linux_vk::Targets targets(device);
    uint32_t image = 0;
    CHECK(targets.acquire(VK_NULL_HANDLE, &image) == VK_TIMEOUT);
    CHECK(waits == std::vector<uint64_t>{1'000'000'000 / 60});
}

TEST_CASE("instrument surface: close retires an acquire without a window draw") {
    enum Event { Submitted, FenceWait, DeviceWait, DestroyFence, DestroyPool, DestroyImage };
    static std::vector<Event> events;
    static VkResult submit_result, idle_result;
    events.clear();
    submit_result = VK_SUCCESS;
    idle_result = VK_SUCCESS;
    SUBCASE("the device retires after a failed fence wait") {}
    SUBCASE("the device reports loss after a failed fence wait") { idle_result = VK_ERROR_DEVICE_LOST; }
    SUBCASE("device retirement remains uncertain") { idle_result = VK_ERROR_OUT_OF_HOST_MEMORY; }
    SUBCASE("queue submission reports failure") { submit_result = VK_ERROR_DEVICE_LOST; }

    // Supply the reader's Vulkan calls through the same per-device table as a real device.
    auto device = std::make_shared<gfx::VulkanDevice>();
    device->external_fd = true;
    auto& vk = device->vk;
    vk.vkCreateCommandPool = [](VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*,
                                VkCommandPool* pool) {
        *pool = reinterpret_cast<VkCommandPool>(uintptr_t{1});
        return VK_SUCCESS;
    };
    vk.vkAllocateCommandBuffers = [](VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer* command) {
        *command = reinterpret_cast<VkCommandBuffer>(uintptr_t{1});
        return VK_SUCCESS;
    };
    vk.vkCreateFence = [](VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* fence) {
        *fence = reinterpret_cast<VkFence>(uintptr_t{1});
        return VK_SUCCESS;
    };
    vk.vkResetCommandPool = [](VkDevice, VkCommandPool, VkCommandPoolResetFlags) { return VK_SUCCESS; };
    vk.vkBeginCommandBuffer = [](VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; };
    vk.vkCmdPipelineBarrier = [](VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags,
                                 uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*,
                                 uint32_t, const VkImageMemoryBarrier*) {};
    vk.vkEndCommandBuffer = [](VkCommandBuffer) { return VK_SUCCESS; };
    vk.vkResetFences = [](VkDevice, uint32_t, const VkFence*) { return VK_SUCCESS; };
    vk.vkQueueSubmit = [](VkQueue, uint32_t, const VkSubmitInfo*, VkFence) {
        events.push_back(Submitted);
        return submit_result;
    };
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) {
        events.push_back(FenceWait);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    };
    vk.vkDeviceWaitIdle = [](VkDevice) {
        events.push_back(DeviceWait);
        return idle_result;
    };
    vk.vkDestroyFence = [](VkDevice, VkFence, const VkAllocationCallbacks*) { events.push_back(DestroyFence); };
    vk.vkDestroyCommandPool = [](VkDevice, VkCommandPool, const VkAllocationCallbacks*) {
        events.push_back(DestroyPool);
    };
    vk.vkDestroyImage = [](VkDevice, VkImage, const VkAllocationCallbacks*) { events.push_back(DestroyImage); };

    auto image = std::make_shared<SlotImage>();
    image->device = device;
    image->image = reinterpret_cast<VkImage>(uintptr_t{1});
    const std::weak_ptr<SlotImage> image_lifetime = image;
    const std::weak_ptr<gfx::VulkanDevice> device_lifetime = device;
    std::string error;
    auto reader = SlotReader::create(device, &error);
    REQUIRE_MESSAGE(reader, error);
    REQUIRE(reader->acquire(image) == (submit_result == VK_SUCCESS));

    // A skipped window draw adds no renderer submission to hold the image.
    image.reset();
    device.reset();
    REQUIRE_FALSE(image_lifetime.expired());
    REQUIRE_FALSE(device_lifetime.expired());
    reader.reset();

    std::vector<Event> expected{Submitted};
    if (submit_result == VK_SUCCESS) expected.push_back(FenceWait);
    expected.push_back(DeviceWait);
    const bool retired = idle_result == VK_SUCCESS || idle_result == VK_ERROR_DEVICE_LOST;
    if (retired) expected.insert(expected.end(), {DestroyFence, DestroyPool, DestroyImage});
    CHECK(events == expected);
    CHECK(image_lifetime.expired() == retired);
    CHECK(device_lifetime.expired() == retired);
}

TEST_CASE("instrument surface: two devices share a slot through an opaque descriptor") {
    std::string error;
    auto storage = caliper_producer_linux::CudaStorage::create(0, &error);
    INFO(error);
    REQUIRE(storage);
    {
        SlotCanvas canvas;
        const auto child = canvas.vulkan.device();
        auto app = b2_device(storage->uuid());
        DeviceIds child_ids{}, app_ids{};
        REQUIRE(device_ids(*child, child_ids));
        REQUIRE(device_ids(*app, app_ids));
        REQUIRE(child_ids == app_ids);
        DeviceIds parsed{};
        REQUIRE(parse_ids(format_ids(app_ids).c_str(), parsed));
        CHECK(parsed == app_ids);

        int pair[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
        Fd child_socket(pair[1]), app_socket(pair[0]);
        auto reader = SlotReader::create(app, &error);
        REQUIRE(reader);
        Sampler sampler(app);
        DescriptorReader descriptors;

        // A new slot: the descriptor comes with the ready reply.
        const auto first = slot_extent(32, 24, 2, 2);
        auto exported = canvas.slot(first);
        canvas.draw(*exported, kFirst);
        REQUIRE(send_reply(child_socket.fd, Reply{ReplyKind::ready, 0, 1}, export_slot(*exported)));
        int fd = -1;
        auto reply = receive(app_socket.fd, descriptors, fd);
        CHECK(reply.surface_id == 1);
        REQUIRE(fd >= 0);
        auto imported = import_slot(app, first, fd, &error);
        REQUIRE(imported);
        REQUIRE(reader->acquire(imported));
        check_pixels(sampler.read(*imported), kFirst);
        wait_acquired(*reader);

        // The same slot again: no descriptor, a second color after the app fence.
        canvas.draw(*exported, kSecond);
        REQUIRE(send_reply(child_socket.fd, Reply{ReplyKind::ready, 0, 0}, -1));
        reply = receive(app_socket.fd, descriptors, fd);
        CHECK(reply.surface_id == 0);
        CHECK(fd == -1);
        REQUIRE(reader->acquire(imported));
        check_pixels(sampler.read(*imported), kSecond);
        wait_acquired(*reader);
        CHECK(app->validation_messages->load() == 0);
        // The first frame uploads the font atlas. The driver holds a descriptor for that upload until the next frame.
        const size_t descriptors_open = open_descriptors();

        // A new size replaces the slot on both sides and leaves no descriptor open.
        const auto second = slot_extent(20, 10, 2, 2);
        exported.reset();
        exported = canvas.slot(second);
        canvas.draw(*exported, kThird);
        REQUIRE(send_reply(child_socket.fd, Reply{ReplyKind::ready, 0, 2}, export_slot(*exported)));
        reply = receive(app_socket.fd, descriptors, fd);
        CHECK(reply.surface_id == 2);
        REQUIRE(fd >= 0);
        imported = import_slot(app, second, fd, &error);
        REQUIRE(imported);
        REQUIRE(reader->acquire(imported));
        check_pixels(sampler.read(*imported), kThird);
        wait_acquired(*reader);
        CHECK(open_descriptors() == descriptors_open);
        CHECK(app->validation_messages->load() == 0);
    }
    REQUIRE(storage->close(&error));
}

TEST_CASE("instrument surface: a slot waits for the tensor update that it draws") {
    std::string error;
    auto storage = caliper_producer_linux::CudaStorage::create(0, &error);
    INFO(error);
    REQUIRE(storage);
    {
        SlotCanvas canvas;
        const auto child = canvas.vulkan.device();
        auto app = b2_device(storage->uuid());
        auto reader = SlotReader::create(app, &error);
        REQUIRE(reader);
        Sampler sampler(app);
        const VkExtent2D extent{device_tensor::kHalf, device_tensor::kHeight};
        auto exported = canvas.slot(extent);
        const std::shared_ptr<SlotImage> imported = import_slot(app, extent, export_slot(*exported), &error);
        REQUIRE(imported);
        const auto shown = [&] {
            REQUIRE(reader->acquire(imported));
            auto pixels = sampler.read(*imported);
            wait_acquired(*reader);
            ImGui::SetCurrentContext(canvas.context);
            return pixels;
        };

        const auto first = device_tensor::pixels(0, 1), second = device_tensor::pixels(1, 2);
        const size_t bytes = first.size() * sizeof(uint32_t);
        void *source = nullptr, *values = nullptr, *next = nullptr;
        for (void** memory : {&source, &values, &next}) REQUIRE(cudaMalloc(memory, bytes) == cudaSuccess);
        REQUIRE(cudaMemcpy(source, first.data(), bytes, cudaMemcpyHostToDevice) == cudaSuccess);
        REQUIRE(cudaMemcpy(next, second.data(), bytes, cudaMemcpyHostToDevice) == cudaSuccess);
        REQUIRE(cudaMemset(values, 0, bytes) == cudaSuccess);
        CaliperTensor tensor{};
        tensor.struct_size = sizeof(tensor);
        tensor.data = values;
        tensor.device = CALIPER_DEV_CUDA;
        tensor.dtype = CALIPER_DT_U8;
        tensor.ndim = 3;
        tensor.shape[0] = extent.height, tensor.shape[1] = extent.width, tensor.shape[2] = 4;
        tensor.strides[0] = int64_t(extent.width) * 4, tensor.strides[1] = 4, tensor.strides[2] = 1;
        {
            caliper_host::TensorBridge bridge(*canvas.renderer);
            static caliper_test::HeldStream* model;
            static std::function<void()> submitted;
            static PFN_vkQueueSubmit submit;
            // The first texture loads the kernels for images, and CUDA waits for every stream when it loads a module.
            const auto loaded = bridge.texture_from_tensor(&tensor, 0);
            REQUIRE(loaded != 0);
            caliper_test::HeldStream held;
            model = &held;
            REQUIRE(cudaMemcpyAsync(values, source, bytes, cudaMemcpyDeviceToDevice, held.stream) == cudaSuccess);
            tensor.stream = held.stream;
            const auto texture = bridge.texture_from_tensor(&tensor, 0);
            REQUIRE(texture != 0);
            const auto image = [&](ImDrawList& list, ImVec2 size) {
                list.AddImage(static_cast<ImTextureID>(texture), {0, 0}, size);
            };
            // The stream holds its work until the GPU has the frame of the slot. The next update then finds the
            // image of this frame in use.
            submitted = [&] {
                CHECK(model->held());
                CaliperTensor update = tensor;
                update.data = next;
                update.stream = nullptr;
                CHECK(bridge.update_texture(texture, &update));
                model->open();
            };
            canvas.draw(*exported, image, [&] {
                submit = std::exchange(child->vk.vkQueueSubmit,
                    [](VkQueue queue, uint32_t count, const VkSubmitInfo* work, VkFence fence) {
                        const auto run = std::exchange(submitted, nullptr);
                        const auto result = submit(queue, count, work, fence);
                        if (run) run();
                        return result;
                    });
            });
            child->vk.vkQueueSubmit = submit;
            check_pixels(shown(), first);
            canvas.draw(*exported, image);
            check_pixels(shown(), second);
            bridge.release_texture(texture);
            bridge.release_texture(loaded);
        }
        cudaDeviceSynchronize();
        for (void* memory : {source, values, next}) cudaFree(memory);
        CHECK(app->validation_messages->load() == 0);
    }
    REQUIRE(storage->close(&error));
}

TEST_CASE("instrument surface: the child ends when the app ends") {
    // The orphaned child comes to this process, thus the test can read its exit status.
    REQUIRE(prctl(PR_SET_CHILD_SUBREAPER, 1) == 0);
    const auto data = caliper_test::unique_temp_path("instrument-surface");
    {
        auto core = process_test_core(data);
        const DeviceIds ids = process_test_device_ids();

        int frames[2], pipe_fds[2];
        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, frames) == 0);
        Fd app_socket(frames[0]), child_socket(frames[1]);
        REQUIRE(pipe2(pipe_fds, O_CLOEXEC) == 0);
        Fd helper_input(pipe_fds[0]), helper_release(pipe_fds[1]);
        auto server = service::Server::start(app_socket.fd, "ai.caliperapp.hello-world");
        REQUIRE(server);

        // The helper starts the child in the background with the frame socket
        // as its stdin and passes its own pid, as the app does. Then the helper
        // waits for the end of its stdin.
        const std::string host = CALIPER_TEST_INSTRUMENT_HOST;
        const std::string manifest = std::string(CALIPER_TEST_INSTRUMENTS_DIR) + "/hello_world.caliper.toml";
        const std::string hex = format_ids(ids);
        const std::string parent = data.string();
        std::vector<std::string> args{"/bin/sh", "-c",
            "\"$0\" \"$$\" \"$1\" \"$2\" \"$3\" \"$4\" <&3 3<&- & exec 3<&-; read -r line",
            host, hex, manifest, "ai.caliperapp.hello-world", parent};
        std::vector<char*> argv;
        for (auto& arg : args) argv.push_back(arg.data());
        argv.push_back(nullptr);
        // The two sources stay above the target numbers of the spawn.
        Fd frame_source(fcntl(child_socket.fd, F_DUPFD_CLOEXEC, 10));
        Fd input_source(fcntl(helper_input.fd, F_DUPFD_CLOEXEC, 10));
        REQUIRE(frame_source.fd >= 10);
        REQUIRE(input_source.fd >= 10);
        posix_spawn_file_actions_t actions;
        REQUIRE(posix_spawn_file_actions_init(&actions) == 0);
        REQUIRE(posix_spawn_file_actions_adddup2(&actions, input_source.fd, STDIN_FILENO) == 0);
        REQUIRE(posix_spawn_file_actions_adddup2(&actions, frame_source.fd, 3) == 0);
        pid_t helper = -1;
        const int spawned = posix_spawn(&helper, "/bin/sh", &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
        REQUIRE(spawned == 0);
        frame_source.reset();
        input_source.reset();
        child_socket.reset();
        helper_input.reset();

        // The child sends started only after its parent watch starts.
        DescriptorReader descriptors;
        for (bool started = false; !started;) {
            int fd = -1;
            const auto reply = receive(app_socket.fd, descriptors, fd);
            CHECK(fd == -1);
            if (fd >= 0) close(fd);
            switch (reply.kind) {
            case ReplyKind::service: {
                const Request accept{Kind::accept_service};
                REQUIRE(send(app_socket.fd, &accept, sizeof(accept), MSG_NOSIGNAL) == sizeof(accept));
                break;
            }
            case ReplyKind::started:
                started = true;
                break;
            default:
                FAIL("Unexpected reply from the instrument host: " << reply.text);
            }
        }

        // The frame socket stays open, thus only the parent watch can end the child.
        helper_release.reset();
        int reaped = 0, host_status = -1;
        while (reaped < 2) {
            int status = 0;
            const pid_t pid = waitpid(-1, &status, 0);
            REQUIRE(pid > 0);
            ++reaped;
            if (pid != helper) host_status = status;
        }
        REQUIRE(WIFEXITED(host_status));
        CHECK(WEXITSTATUS(host_status) == 0);
    }
    std::error_code ignored;
    fs::remove_all(data, ignored);
}

TEST_CASE("instrument process: app close at the first startup service request") {
    const auto data = caliper_test::unique_temp_path("instrument-startup");
    {
        auto core = process_test_core(data);
        InstrumentProcess child(data, std::string(CALIPER_TEST_INSTRUMENTS_DIR) + "/hello_world.caliper.toml",
                                "ai.caliperapp.hello-world");
        const auto& app_socket = child.socket;

        DescriptorReader descriptors;
        int fd = -1;
        const auto reply = receive(app_socket.fd, descriptors, fd);
        Fd transferred(fd);
        REQUIRE(fd == -1);
        REQUIRE_MESSAGE(reply.kind == ReplyKind::service, reply.text);
        CHECK(std::string(reply.text) == CALIPER_UI_V1);

        int expected_exit = EXIT_SUCCESS;
        SUBCASE("no acknowledgment") {}
        SUBCASE("a partial acknowledgment") {
            const Request accept{Kind::accept_service};
            REQUIRE(send(app_socket.fd, &accept, sizeof(accept.kind), MSG_NOSIGNAL) == sizeof(accept.kind));
            expected_exit = EXIT_FAILURE;
        }
        SUBCASE("an invalid acknowledgment") {
            const Request unexpected{Kind::frame};
            REQUIRE(send(app_socket.fd, &unexpected, sizeof(unexpected), MSG_NOSIGNAL) == sizeof(unexpected));
            expected_exit = EXIT_FAILURE;
        }
        REQUIRE(shutdown(app_socket.fd, SHUT_WR) == 0);
        if (expected_exit == EXIT_FAILURE) {
            const auto fault = receive(app_socket.fd, descriptors, fd);
            Fd fault_descriptor(fd);
            CHECK(fd == -1);
            CHECK(fault.kind == ReplyKind::fault);
        }
        char extra = 0;
        CHECK(descriptors.receive(app_socket.fd, &extra, sizeof(extra)) == 0);
        int status = 0;
        REQUIRE(child.reap(status));
        REQUIRE(WIFEXITED(status));
        CHECK(WEXITSTATUS(status) == expected_exit);
    }
    std::error_code ignored;
    fs::remove_all(data, ignored);
}

TEST_CASE("instrument process: each frame shows a device tensor and an imported allocation") {
    const auto data = caliper_test::unique_temp_path("instrument-tensor");
    std::string error;
    auto storage = caliper_producer_linux::CudaStorage::create(0, &error);
    INFO(error);
    REQUIRE(storage);
    {
        auto core = process_test_core(data);
        auto app = b2_device(storage->uuid());
        auto reader = SlotReader::create(app, &error);
        REQUIRE(reader);
        Sampler sampler(app);
        InstrumentProcess child(data, std::string(CALIPER_TEST_FIXTURES_DIR) + "/device_tensor.caliper.toml",
                                "ai.caliperapp.test.device-tensor");
        DescriptorReader descriptors;
        const auto send_request = [&](const Request& request) {
            REQUIRE(send(child.socket.fd, &request, sizeof(request), MSG_NOSIGNAL) == sizeof(request));
        };
        int fd = -1;
        auto reply = receive(child.socket.fd, descriptors, fd);
        for (; reply.kind == ReplyKind::service; reply = receive(child.socket.fd, descriptors, fd))
            send_request({Kind::accept_service});
        REQUIRE_MESSAGE(reply.kind == ReplyKind::started, reply.text);

        // The slots alternate, as in the app. Each frame has new values.
        const VkExtent2D extent{2 * device_tensor::kHalf, device_tensor::kHeight};
        std::shared_ptr<SlotImage> slots[2];
        for (int frame = 1; frame <= 4; ++frame) {
            CAPTURE(frame);
            Request request{Kind::frame, uint32_t(frame % 2), float(extent.width), float(extent.height), 1, 1};
            request.frame.struct_size = sizeof(request.frame);
            send_request(request);
            reply = receive(child.socket.fd, descriptors, fd);
            REQUIRE_MESSAGE(reply.kind == ReplyKind::ready, reply.text);
            auto& slot = slots[reply.slot];
            if (fd >= 0) slot = import_slot(app, extent, fd, &error);
            REQUIRE(slot);
            REQUIRE(reader->acquire(slot));
            const auto pixels = sampler.read(*slot);
            wait_acquired(*reader);
            for (int half = 0; half < 2; ++half) {
                CAPTURE(half);
                std::vector<uint32_t> part;
                for (size_t y = 0; y < extent.height; ++y) {
                    const auto row = pixels.begin() + ptrdiff_t(y * extent.width + half * device_tensor::kHalf);
                    part.insert(part.end(), row, row + device_tensor::kHalf);
                }
                check_pixels(part, device_tensor::pixels(half, frame));
            }
        }
        CHECK(app->validation_messages->load() == 0);
        REQUIRE(shutdown(child.socket.fd, SHUT_WR) == 0);
        int status = 0;
        REQUIRE(child.reap(status));
        REQUIRE(WIFEXITED(status));
        CHECK(WEXITSTATUS(status) == 0);
    }
    REQUIRE(storage->close(&error));
    std::error_code ignored;
    fs::remove_all(data, ignored);
}
