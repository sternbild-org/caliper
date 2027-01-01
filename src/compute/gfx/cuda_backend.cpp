// Compute on CUDA behind the hooks of gfx.h. The core checked each call before a
// hook runs. A texture or a draw has no CUDA form, thus its hooks refuse.
#include "compute/gfx/cuda_backend.h"

#include "compute/gfx/backend_impl.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace caliper_gfx {
namespace {

using caliper::device::Allocation;
using caliper::device::KernelBuffer;
using caliper::device::KernelStatus;

constexpr const char* kComputeOnly = "the CUDA backend runs compute programs only";

Caps cuda_caps() {
    Caps caps;
    caps.bits = kCapPersistentMap | kCapBlockingWait | kCapTimestamps | kCapImportDeviceAddress;
    caps.backend = "cuda";
    // A kernel argument is an address and a 64-bit length. The device memory is the only limit.
    caps.limits.max_buffer_size = caps.limits.max_storage_buffer_binding_size =
        std::numeric_limits<uint64_t>::max();
    caps.limits.max_storage_buffers_per_stage = kMaxBindGroups * kMaxBindingsPerGroup;
    caps.limits.max_storage_buffers_in_vertex_stage = 0;
    caps.limits.min_storage_buffer_offset_alignment = 4;  // the kernel loads words of 4 bytes
    return caps;
}

template <class T> T& at(std::vector<T>& slots, uint32_t slot) {
    if (slots.size() <= slot) slots.resize(size_t(slot) + 1);
    return slots[slot];
}

class CudaBackend final : public Backend {
public:
    CudaBackend(std::shared_ptr<caliper::device::Storage> storage, std::shared_ptr<caliper::device::Kernels> kernels)
        : Backend(cuda_caps()), storage_(std::move(storage)), kernels_(std::move(kernels)) {}
    // A kernel must end before its code and its buffers go.
    ~CudaBackend() override { finish(); }

    std::shared_ptr<Allocation> allocation(Buffer buffer) {
        return alive(buffer) ? buffers_[handle_slot(buffer.id)].allocation : nullptr;
    }

protected:
    bool on_create_buffer(uint32_t slot, const BufferDesc& desc, std::string* error) override {
        auto allocation = storage_->allocate(desc.size, 1, error);
        if (!allocation) return false;
        at(buffers_, slot) = {allocation->info().device_base, std::move(allocation), {}};
        return true;
    }
    bool on_create_program(uint32_t slot, const ProgramDesc& desc, std::string* error) override {
        if (!desc.cuda || desc.entry_count != 1) {
            *error = "a CUDA program is one kernel text with one entry point";
            return false;
        }
        return bool(at(programs_, slot) = kernels_->load(desc.cuda, *error));
    }
    bool on_create_compute_pipeline(uint32_t slot, const ComputePipelineDesc& desc, std::string*) override {
        const uint16_t* size = program_info(desc.program).entries.front().workgroup_size;
        at(pipelines_, slot) = {programs_[handle_slot(desc.program.id)], uint32_t(size[0]) * size[1] * size[2]};
        return true;
    }
    bool on_create_bind_group(uint32_t, const BindGroupDesc&, std::string*) override { return true; }

    void on_destroy(uint64_t handle) override {
        const uint32_t slot = handle_slot(handle);
        if (handle_kind(handle) == HandleKind::Buffer) buffers_[slot] = {};
        if (handle_kind(handle) == HandleKind::Program) programs_[slot] = {};
        if (handle_kind(handle) == HandleKind::Pipeline) pipelines_[slot] = {};
    }

    bool on_prepare_buffer_write(Serial, std::string*) override {
        finish();
        return true;
    }
    bool on_write_buffer(uint32_t slot, uint64_t offset, const void* data, uint64_t size,
                         bool, std::string*) override {
        std::memcpy(static_cast<uint8_t*>(on_mapped(slot)) + offset, data, size_t(size));
        return true;
    }
    void* on_mapped(uint32_t slot) override {
        const auto& allocation = buffers_[slot].allocation;
        return allocation ? allocation->info().host_base : nullptr;
    }
    bool on_import_buffer(uint32_t slot, const ExternalMemory& memory, ImportResult* result) override {
        if (memory.kind != ExternalKind::DeviceAddress) {
            result->reason = "the CUDA backend imports a device address only";
            return false;
        }
        at(buffers_, slot) = {uint64_t(reinterpret_cast<uintptr_t>(memory.handle)), {}, memory.owner};
        result->route = Route::InPlace;
        return true;
    }

    bool on_submit(Serial serial, const Frame& frame, Stats*, std::string* error) override {
        finish();  // the arena holds the uniforms of one submit
        const auto uniforms = frame.arena();
        if (!uniforms.empty()) {
            if (!arena_ || arena_->info().allocation_bytes < uniforms.size)
                arena_ = storage_->allocate(uniforms.size, 1, error);
            if (!arena_) return false;
            std::memcpy(arena_->info().host_base, uniforms.data, uniforms.size);
        }
        pending_ = serial;
        for (const Pass& pass : frame.passes()) {
            const auto* dispatch = std::get_if<DispatchPass>(&pass);
            if (!dispatch) continue;  // a drained wait, because each other pass needs a texture or an event
            std::string why;
            const auto status = launch(*dispatch, why);
            if (status == KernelStatus::Done) continue;
            // The earlier passes of the frame ran. The wait ends them before the caller sees the outputs.
            if (status == KernelStatus::Lost || kernels_->wait(nullptr, why) == KernelStatus::Lost)
                return end(why, true);
            return end(why, false);
        }
        return true;
    }
    bool on_wait(Serial) override {
        finish();
        return true;
    }

    bool on_create_texture(uint32_t, const TextureDesc&, std::string* error) override { return refuse(error); }
    bool on_create_sampler(uint32_t, const SamplerDesc&, std::string* error) override { return refuse(error); }
    bool on_create_render_pipeline(uint32_t, const RenderPipelineDesc&, std::string* error) override {
        return refuse(error);
    }
    bool on_write_texture(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, const void*, uint32_t, bool,
                          std::string* error) override {
        return refuse(error);
    }
    bool on_import_texture(uint32_t, const ExternalTexture&, ImportResult* result) override {
        return refuse(&result->reason);
    }
    bool on_read_texture(Serial, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                         std::string* error) override {
        return refuse(error);
    }
    void on_take_readback(uint32_t, std::vector<uint8_t>*) override {}
    uint64_t on_imgui_texture_id(uint32_t) override { return 0; }

private:
    struct Memory {
        uint64_t address = 0;
        std::shared_ptr<Allocation> allocation;  // null for an import
        std::shared_ptr<void> owner;             // keeps an import until its last use
    };
    struct Kernel {
        std::shared_ptr<void> code;
        uint32_t invocations = 0;  // of one workgroup
    };

    static bool refuse(std::string* error) {
        *error = kComputeOnly;
        return false;
    }

    // The kernel has one argument for each binding, in (group, binding) order.
    KernelStatus launch(const DispatchPass& dispatch, std::string& error) {
        std::vector<KernelBuffer> arguments;
        size_t dynamic = 0;
        for (const BindingDesc& binding : pipeline_info(dispatch.pipeline).layout->bindings) {
            const auto& entries = bind_group_info(dispatch.groups[binding.group]).entries;
            const auto entry = std::find_if(entries.begin(), entries.end(),
                                            [&](const BindEntry& e) { return e.binding == binding.binding; });
            const uint64_t base = entry->buffer == kArena ? arena_->info().device_base
                                                          : buffers_[handle_slot(entry->buffer.id)].address;
            const uint64_t offset = binding.dynamic ? dispatch.dynamic_offsets[dynamic++] : 0;
            arguments.push_back({base + entry->offset + offset, entry->size});
        }
        const Kernel& kernel = pipelines_[handle_slot(dispatch.pipeline.id)];
        return kernels_->launch(kernel.code.get(), {dispatch.x, dispatch.y, dispatch.z}, kernel.invocations, arguments,
                                error);
    }

    // The submit counts as made, because an earlier pass can have written its outputs.
    bool end(const std::string& why, bool device_lost) {
        ended(std::exchange(pending_, 0), why, device_lost);
        return true;
    }

    void finish() {
        if (!pending_) return;
        double milliseconds = -1;
        std::string why;
        if (kernels_->wait(&milliseconds, why) == KernelStatus::Done) complete(std::exchange(pending_, 0), milliseconds);
        else end(why, true);
    }

    std::shared_ptr<caliper::device::Storage> storage_;
    std::shared_ptr<caliper::device::Kernels> kernels_;
    std::vector<Memory> buffers_;
    std::vector<std::shared_ptr<void>> programs_;
    std::vector<Kernel> pipelines_;
    std::shared_ptr<Allocation> arena_;
    Serial pending_ = 0;  // the one submit whose kernels have not ended
};

}  // namespace

std::unique_ptr<Backend> make_cuda_backend(std::shared_ptr<caliper::device::Storage> storage,
                                           std::shared_ptr<caliper::device::Kernels> kernels) {
    return std::make_unique<CudaBackend>(std::move(storage), std::move(kernels));
}

std::shared_ptr<Allocation> cuda_allocation(Backend& backend, Buffer buffer) {
    auto* cuda = dynamic_cast<CudaBackend*>(&backend);
    return cuda ? cuda->allocation(buffer) : nullptr;
}

}  // namespace caliper_gfx
