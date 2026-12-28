#include "runtime/renderer/vulkan_tensors.h"

#include "compute/device/device_adapter.h"
#include "gpu/colormaps/colormap_keys.h"
#include "gpu/shaders/generated/programs_vulkan.h"
#include "runtime/tensor_bridge/tensor_bridge.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <utility>

namespace caliper_host {
namespace {
namespace gpu = caliper_gfx;
namespace shaders = caliper_gfx::shaders;

constexpr uint64_t kTexel = 4;  // bytes of one f32 value and of one RGBA8 pixel

bool same_size(const VulkanTexture& target, const CaliperTensor& t) {
    return t.shape[0] == target.height && t.shape[1] == target.width && t.strides[0] > 0 && t.strides[1] > 0;
}

}  // namespace

std::unique_ptr<VulkanTensors> VulkanTensors::create(std::shared_ptr<gpu::VulkanDevice> device, gpu::Backend& graphics,
                                                     gpu::VulkanTextureSink& sink, std::string& reason) {
    std::unique_ptr<VulkanTensors> out(new VulkanTensors(std::move(device), graphics, sink));
    if (!gpu::shares_with_devices(*out->device_)) {
        reason = "The Vulkan device cannot share memory and timeline events.";
        return {};
    }
    out->pair_ = caliper::device::pair(out->device_->uuid.data(), reason);
    if (!out->pair_ || !out->pair_->current() || !out->pair_->supports_events() || !out->pair_->supports_images()) {
        if (reason.empty()) reason = "No device adapter shares images and events with this GPU.";
        return {};
    }
    out->frames_ = gpu::make_shared_event(out->device_, &reason);
    if (!out->frames_) return {};
    const auto handle = out->frames_->share(&reason);
    if (!handle) return {};
    out->device_frames_ = out->pair_->import_event(handle.get());
    if (!out->device_frames_) {
        reason = "The device adapter could not import the frame event.";
        return {};
    }
    return out;
}

VulkanTensors::~VulkanTensors() {
    // Vulkan cannot see a kernel that has not signaled yet. Its image must stay until then.
    for (auto& entry : states_) released_.push_back(std::move(entry.second));
    for (const auto& s : released_)
        if (s->value) s->event->wait(s->value);
    for (const auto& entry : allocations_) graphics_.release(entry.second.buffer);
    for (const auto& p : programs_) {
        if (p.colors) graphics_.release(p.colors);
        if (p.pipeline) graphics_.release(p.pipeline);
        if (p.program) graphics_.release(p.program);
    }
}

bool VulkanTensors::refuse(const std::string& reason) {
    if (reported_.insert(reason).second) std::fprintf(stderr, "[vulkan] device update refused: %s\n", reason.c_str());
    return false;
}

uint64_t VulkanTensors::State::bytes() const {
    uint64_t sum = buffer ? buffer->allocated : 0;
    for (const auto& image : images)
        if (image.shared) sum += image.shared->allocated;
    return sum;
}

bool VulkanTensors::unused(const State& s) const {
    return s.frame <= ended_ && (!s.serial || graphics_.completed(s.serial)) && s.event->reached(s.value) &&
           std::all_of(std::begin(s.images), std::end(s.images),
                       [](const Image& image) { return !image.shared || image.shared->ready(); });
}

void VulkanTensors::drop(size_t released) {
    for (const auto& image : released_[released]->images) {
        drawn_.erase(image.descriptor);
        sink_.release(image.descriptor);
    }
    released_.erase(released_.begin() + released);
}

template <class Make> bool VulkanTensors::allocate_with(Make make) {
    if (make()) return true;
    const size_t before = released_.size();
    for (size_t i = before; i-- > 0;)
        if (unused(*released_[i])) drop(i);
    return released_.size() < before && make();
}

void VulkanTensors::trim() {
    uint64_t used = 0;
    for (const auto& entry : states_) used += entry.second->bytes();
    uint64_t all = used;
    for (const auto& s : released_) {
        all += s->bytes();
        if (!unused(*s)) used += s->bytes();
    }
    most_bytes_ = std::max(most_bytes_, used);
    for (size_t i = 0; i < released_.size() && all > most_bytes_;) {
        if (unused(*released_[i])) {
            all -= released_[i]->bytes();
            drop(i);
        } else {
            ++i;
        }
    }
}

VulkanTensors::State* VulkanTensors::state(const VulkanTexture& target) {
    const auto found = states_.find(target.handle.id);
    if (found != states_.end()) return found->second.get();
    std::unique_ptr<State> s;
    const auto same = std::find_if(released_.begin(), released_.end(), [&](const auto& r) {
        return r->target.width == target.width && r->target.height == target.height && unused(*r);
    });
    if (same != released_.end()) {
        s = std::move(*same);
        released_.erase(same);
        // The sink frees the old views later, thus each new descriptor differs from the old ones.
        for (auto& image : s->images) {
            drawn_.erase(std::exchange(image.descriptor, 0));
            image.view.reset();
        }
        s->front = -1;
    } else {
        std::string error;
        s = std::make_unique<State>();
        if (!allocate_with([&] {
                s->event = gpu::make_shared_event(device_, &error);
                const auto handle = s->event ? s->event->share(&error) : gpu::SharedHandle();
                if (handle) s->producer = pair_->import_event(handle.get());
                return s->producer != nullptr;
            })) {
            refuse(error.empty() ? "The device adapter could not import the event of the texture." : error);
            return nullptr;
        }
    }
    s->target = target;
    return states_.emplace(target.handle.id, std::move(s)).first->second.get();
}

bool VulkanTensors::prepare(State& s, Image& image) {
    std::string error;
    if (!image.writer) {
        const int width = s.target.width, height = s.target.height;
        if (!allocate_with([&] {
                auto shared = gpu::make_shared_image(device_, {uint32_t(width), uint32_t(height)}, *s.event,
                                                     s.value + 1, &error);
                if (!shared) return false;
                ++s.value;
                const auto handle = shared->share(&error);
                if (handle) image.writer = pair_->import_image(handle.get(), shared->allocated, width, height);
                if (image.writer) image.shared = std::move(shared);
                else s.event->wait(s.value);  // the new image must stay until its layout change ends
                return image.writer != nullptr;
            }))
            return refuse(error.empty() ? "The device adapter could not import the image of the texture." : error);
        trim();
    }
    if (!image.descriptor) {
        image.view = gpu::make_shared_view(image.shared, &error);
        if (image.view) image.descriptor = sink_.sample(image.view->view, VK_IMAGE_LAYOUT_GENERAL, image.view);
        if (!image.descriptor)
            return refuse(error.empty() ? "The renderer has no descriptor for the image of the texture." : error);
    }
    return true;
}

bool VulkanTensors::update(const VulkanTexture& target, const CaliperTensor& t, const uint32_t* lut, float vmin,
                           float vmax) {
    // The kernel runs in the context of the model, and a bad read there ends the training.
    // Thus each value that the kernel uses has a check here.
    const bool map = t.dtype == CALIPER_DT_F32;
    if (t.device != device() || !t.data) return refuse("The tensor is not on the paired device.");
    if (map ? !lut || t.ndim != 2 || reinterpret_cast<uintptr_t>(t.data) % sizeof(float)
            : t.dtype != CALIPER_DT_U8 || t.ndim != 3 || t.shape[2] < 1 || t.shape[2] > 4 || t.strides[2] <= 0)
        return refuse("The tensor is neither an f32 map nor a u8 image with 1 to 4 channels.");
    if (!same_size(target, t)) return refuse("The tensor and the texture differ in size.");
    const uint64_t bytes = tensor_extent_bytes(t);
    if (!bytes) return refuse("The tensor has an invalid extent.");
    if (!pair_->current()) return refuse("The device context did not start.");
    std::string error;
    const auto memory = caliper::device::wrap(t, 0, bytes, error);
    if (!memory) return refuse(error);
    State* s = state(target);
    if (!s) return false;

    // No frame drew the front image since its last write: write it again. Otherwise take the other one.
    int next = s->front;
    if (next < 0) next = frames_->reached(s->images[0].frame) ? 0 : 1;
    else if (s->images[next].frame) next = 1 - next;
    Image& image = s->images[next];
    if (!prepare(*s, image)) return false;
    if (!s->producer->wait(s->value, t.stream)) return refuse("The stream could not wait for the last update.");
    // The frame almost always ended before this update, and then the stream has no wait.
    if (!frames_->reached(image.frame) && !device_frames_->wait(image.frame, t.stream))
        return refuse("The stream could not wait for the last frame.");
    if (!image.writer->write(t, map ? lut : nullptr, vmin, vmax, error)) return refuse(error);
    if (!s->producer->signal(s->value + 1, t.stream)) return refuse("The stream could not signal the update.");
    ++s->value;
    image.frame = 0;
    show(*s, next);
    last_event_ = s->event;
    last_value_ = s->value;
    last_serial_ = 0;
    last_path_ = map ? "direct-cmap" : "direct-blit";
    return true;
}

void* VulkanTensors::allocate(const VulkanTexture& target, uint64_t bytes) {
    // One f32 value or four bytes for each pixel are the most that a texture takes, thus the
    // memory of a size serves each tensor of that size.
    const uint64_t most = uint64_t(target.width) * target.height * kTexel;
    if (bytes > most) return nullptr;
    State* s = pair_->current() ? state(target) : nullptr;
    if (!s) return nullptr;
    if (s->memory) return s->memory->data();
    std::string error;
    if (!allocate_with([&] {
            s->buffer = gpu::make_shared_buffer(device_, most, &error);
            const auto handle = s->buffer ? s->buffer->share(&error) : gpu::SharedHandle();
            if (handle) s->memory = pair_->import_buffer(handle.get(), s->buffer->allocated);
            return s->memory != nullptr;
        })) {
        s->buffer.reset();
        refuse(error.empty() ? "The device adapter could not import the memory of the texture." : error);
        return nullptr;
    }
    trim();
    return s->memory->data();
}

uint64_t VulkanTensors::import_allocation(void* handle, uint64_t bytes) {
    std::string error;
    auto shared = gpu::import_shared_buffer(device_, handle, bytes, &error);
    if (!shared) {
        refuse(error);
        return 0;
    }
    gpu::ExternalMemory memory;
    memory.kind = gpu::ExternalKind::NativeBuffer;
    memory.handle = shared->buffer;
    memory.size = bytes;
    memory.usage = gpu::kStorage;
    memory.allow_copy = false;
    memory.read_only = true;
    memory.label = "instrument allocation";
    memory.owner = std::move(shared);
    const auto result = graphics_.import_buffer(memory);
    if (!result.buffer) {
        refuse(result.reason);
        return 0;
    }
    allocations_.emplace(++last_allocation_, Allocation{result.buffer, bytes});
    return last_allocation_;
}

void VulkanTensors::release_allocation(uint64_t id) {
    const auto it = allocations_.find(id);
    if (it == allocations_.end()) return;
    graphics_.release(it->second.buffer);  // the layer keeps it until its last submission ends
    allocations_.erase(it);
}

VulkanTensors::Program* VulkanTensors::program(bool colormap) {
    Program& p = programs_[colormap];
    if (p.pipeline && (p.colors || !colormap)) return &p;
    const auto index = uint32_t(colormap ? shaders::ProgramId::colormap_texture : shaders::ProgramId::fill_texture);
    const auto& description = shaders::kVulkanPrograms[index];
    if (!p.program) p.program = graphics_.create_program(description);
    gpu::ComputePipelineDesc pipeline;
    pipeline.program = p.program;
    pipeline.entry = description.entries[0].name;
    if (p.program && !p.pipeline) p.pipeline = graphics_.create_compute_pipeline(pipeline);
    p.workgroup = description.entries[0].workgroup_size;
    if (p.pipeline && colormap) {
        gpu::BindGroupDesc group;
        group.program = p.program;
        group.group = 1;
        group.entry_count = 1;
        group.entries[0].binding = 1;
        group.entries[0].buffer = gpu::kArena;
        p.colors = graphics_.create_bind_group(group);
    }
    if (p.pipeline && (p.colors || !colormap)) return &p;
    refuse(graphics_.last_error());
    return nullptr;
}

bool VulkanTensors::update_from(const VulkanTexture& target, uint64_t allocation, uint64_t offset,
                                const CaliperTensor& t, int32_t colormap, float vmin, float vmax) {
    const auto found = allocations_.find(allocation);
    if (found == allocations_.end()) return refuse("The allocation is not imported.");
    const auto& source = found->second;
    const bool map = t.dtype == CALIPER_DT_F32;
    // The programs read one 32-bit word per pixel, in rows of adjacent pixels.
    if (map ? t.ndim != 2 || t.strides[1] != 1
            : t.dtype != CALIPER_DT_U8 || t.ndim != 3 || t.shape[2] != 4 || t.strides[2] != 1 || t.strides[1] != 4 ||
                  t.strides[0] % kTexel)
        return refuse("The imported tensor is neither an f32 map nor a u8 image with 4 channels.");
    if (!same_size(target, t)) return refuse("The imported tensor and the texture differ in size.");
    const uint64_t bytes = tensor_extent_bytes(t);
    if (!bytes || offset % kTexel || bytes > source.bytes || offset > source.bytes - bytes)
        return refuse("The imported tensor does not fit its allocation.");
    shaders::Cmap colors;
    if (map && !gpu::cmap::derive_block(colormap, vmin, vmax, &colors)) return refuse("The colormap is unknown.");
    Program* p = program(map);
    State* s = p && pair_->current() ? state(target) : nullptr;
    if (!s) return false;

    gpu::BindGroupDesc group;
    group.program = p->program;
    group.group = 0;
    group.entry_count = 3;
    for (uint32_t i = 0; i < group.entry_count; ++i) group.entries[i].binding = i;
    group.entries[0].buffer = gpu::kArena;
    group.entries[1].buffer = source.buffer;
    group.entries[2].texture = target.handle;
    const auto values = graphics_.create_bind_group(group);
    if (!values) return refuse(graphics_.last_error());

    gpu::Frame frame;
    if (t.stream) {
        // The program starts behind the work that the stream already holds. Without a stream, the producer ended.
        if ((s->value && !s->producer->wait(s->value, t.stream)) || !s->producer->signal(s->value + 1, t.stream)) {
            graphics_.release(values);
            return refuse("The stream could not signal the imported tensor.");
        }
        frame.wait({gpu::ExternalSync::Event, s->event->semaphore, ++s->value});
    }
    const uint32_t width = uint32_t(target.width), height = uint32_t(target.height);
    const uint64_t row = map ? uint64_t(t.strides[0]) : uint64_t(t.strides[0]) / kTexel;
    const shaders::TexParams area{width, height, uint32_t(offset / kTexel), uint32_t(row)};
    static_assert(sizeof(shaders::TexParams) == sizeof(shaders::FillParams), "both programs take the same block");
    const gpu::BindGroup groups[] = {values, p->colors};
    const uint32_t offsets[] = {frame.uniform(&area, sizeof(area)), map ? frame.uniform(&colors, sizeof(colors)) : 0};
    const size_t used = map ? 2 : 1;
    frame.dispatch(p->pipeline, {groups, used}, {offsets, used}, (width + p->workgroup[0] - 1) / p->workgroup[0],
                   (height + p->workgroup[1] - 1) / p->workgroup[1], 1);
    const auto serial = graphics_.submit(std::move(frame));
    graphics_.release(values);
    if (!serial) return refuse(graphics_.last_error());
    s->serial = last_serial_ = serial;
    show(*s, -1);
    last_path_ = map ? "compute-imported" : "blit-imported";
    return true;
}

void VulkanTensors::show_layer(const VulkanTexture& target) {
    const auto it = states_.find(target.handle.id);
    if (it != states_.end()) show(*it->second, -1);
}

void VulkanTensors::show(State& s, int front) {
    s.front = front;
    // A held draw list can keep the descriptor of an older image.
    drawn_[s.target.id] = &s;
    for (const auto& image : s.images)
        if (image.descriptor) drawn_[image.descriptor] = &s;
}

void VulkanTensors::retire(const VulkanTexture& target) {
    const auto it = states_.find(target.handle.id);
    if (it == states_.end()) return;
    // The layer frees the descriptor of the texture. A held draw list can still name one of an image.
    drawn_.erase(target.id);
    it->second->front = std::max(it->second->front, 0);
    released_.push_back(std::move(it->second));
    states_.erase(it);
}

void VulkanTensors::wait_last_update() {
    if (last_serial_) graphics_.wait(last_serial_);
    else if (last_event_) last_event_->wait(last_value_);
    last_serial_ = 0;
    last_event_.reset();
}

uint64_t VulkanTensors::draw(uint64_t id, uint64_t frame) {
    const auto it = drawn_.find(id);
    if (it == drawn_.end()) return id;
    State& s = *it->second;
    if (s.front < 0) return s.target.id;
    Image& image = s.images[s.front];
    image.frame = s.frame = frame;
    waits_[s.event->semaphore] = s.value;
    return image.descriptor;
}

std::vector<std::pair<VkSemaphore, uint64_t>> VulkanTensors::take_waits() {
    std::vector<std::pair<VkSemaphore, uint64_t>> out(waits_.begin(), waits_.end());
    waits_.clear();
    return out;
}

std::vector<uint8_t> VulkanTensors::read(uint64_t id) {
    const auto texture = states_.find(id);
    const auto it = drawn_.find(texture == states_.end() ? id : texture->second->target.id);
    if (it == drawn_.end()) return {};
    const State& s = *it->second;
    const Image* image = s.front < 0 ? nullptr : &s.images[s.front];
    for (const auto& drawn : s.images)
        if (drawn.descriptor == id) image = &drawn;
    if (!image) return {};
    const auto& target = s.target;
    const auto& d = *device_;
    const auto& vk = d.vk;
    const VkDeviceSize bytes = VkDeviceSize(target.width) * target.height * kTexel;
    struct Copy {
        const gpu::VulkanDevice& d;
        VkCommandPool pool = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        ~Copy() {
            if (fence) d.vk.vkDestroyFence(d.device, fence, nullptr);
            if (pool) d.vk.vkDestroyCommandPool(d.device, pool, nullptr);
        }
    } copy{d};
    gpu::VulkanBuffer pixels;
    std::string error;
    if (!device_->allocate(pixels, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &error)) return {};
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = d.family;
    const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vk.vkCreateCommandPool(d.device, &pool, nullptr, &copy.pool) != VK_SUCCESS ||
        vk.vkCreateFence(d.device, &fence, nullptr, &copy.fence) != VK_SUCCESS) return {};
    VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocation.commandPool = copy.pool;
    allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocation.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vk.vkAllocateCommandBuffers(d.device, &allocation, &command) != VK_SUCCESS ||
        vk.vkBeginCommandBuffer(command, &begin) != VK_SUCCESS) return {};
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {uint32_t(target.width), uint32_t(target.height), 1};
    vk.vkCmdCopyImageToBuffer(command, image->shared->image, VK_IMAGE_LAYOUT_GENERAL, pixels.buffer, 1,
                              &region);
    VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    visible.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    visible.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vk.vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &visible, 0,
                            nullptr, 0, nullptr);
    if (vk.vkEndCommandBuffer(command) != VK_SUCCESS) return {};
    VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    values.waitSemaphoreValueCount = 1;
    values.pWaitSemaphoreValues = &s.value;
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, &values};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &s.event->semaphore;
    submit.pWaitDstStageMask = &stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    if (vk.vkQueueSubmit(d.queue, 1, &submit, copy.fence) != VK_SUCCESS ||
        vk.vkWaitForFences(d.device, 1, &copy.fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) return {};
    const auto* first = static_cast<const uint8_t*>(pixels.mapped);
    return {first, first + bytes};
}

}  // namespace caliper_host
