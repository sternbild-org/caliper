// Vulkan producer backend. The device adapter owns the registered pages.
// This backend owns shader translation, buffer bindings and queue submission.
#include "compute/producer/producer_linux.h"
#include "compute/gfx/vulkan_pool.h"
#include "compute/gfx/vulkan_backend.h"
#include "compute/gfx/vulkan_device.h"
#include <map>
#include <limits>

namespace {
struct ProducerDevice {
    std::shared_ptr<caliper_gfx::VulkanDevice> device;
    std::shared_ptr<caliper::device::Storage> storage;
    std::map<uint64_t, std::shared_ptr<caliper::device::Allocation>> output_owners;
    void forget_output(uint64_t id) { output_owners.erase(id); }
};

struct NativeShader {
    std::vector<uint32_t> spirv;
    void apply(caliper_gfx::ProgramDesc& desc) const {
        desc.spirv = spirv.data();
        desc.spirv_bytes = uint32_t(spirv.size() * sizeof(uint32_t));
    }
};

void* native_buffer(caliper_gfx::Backend&, caliper_gfx::Buffer) {
    // ABI 6 accepts object buffers only. Linux exports a retained allocation.
    return nullptr;
}
bool lost_at_submit(caliper_gfx::Backend& backend) { return caliper_gfx::vulkan_device_lost(backend); }
void retire_backend(std::unique_ptr<caliper_gfx::Backend> backend) { backend.reset(); }
}  // namespace

#define CALIPER_PRODUCER_POOL
#include "compute/producer/producer_runtime.inc"

namespace {
const char* no_device_message() {
    return "The runtime has no compatible producer and Vulkan device.";
}

bool ensure_device(caliper_producer* rt) {
    return rt->be != nullptr;
}

Buffer make_registered_output(caliper_producer* rt, uint64_t bytes, const char* label) {
    std::string why;
    auto owner = rt->storage->allocate(bytes, rt->device->host_alignment, &why);
    if (!owner) return {};
    const auto& allocation = owner->info();
    caliper::device::ExternalMemory ext;
    ext.kind = ExternalKind::HostMemory;
    ext.handle = allocation.host_base;
    ext.size = allocation.allocation_bytes;
    ext.usage = kStorage;
    ext.allow_copy = false;
    ext.transient = false;
    ext.read_only = false;
    ext.label = label;
    ext.owner = owner;
    auto imported = rt->be->import_buffer(ext);
    if (!imported.buffer || imported.route != Route::InPlace || imported.bytes_copied != 0) {
        if (imported.buffer) rt->be->release(imported.buffer);
        return {};
    }
    std::memset(allocation.host_base, 0, size_t(bytes));
    rt->output_owners.emplace(imported.buffer.id, std::move(owner));
    return imported.buffer;
}

// A retained output keeps its pages through the caller's final device read. A new run receives
// separate pages and preserves the previous buffer state before the shader updates it.
bool refresh_outputs(caliper_producer* rt, Prog& p, std::string* why) {
    auto next = p.arrays;
    std::vector<size_t> changed;
    auto discard = [&] {
        for (size_t i : changed) {
            rt->be->release(next[i].buffer);
            rt->output_owners.erase(next[i].buffer.id);
        }
    };
    for (size_t i = 0; i < next.size(); ++i) {
        auto it = rt->output_owners.find(next[i].buffer.id);
        if (it == rt->output_owners.end()) {
            *why = "The device output allocation owner is missing.";
            discard();
            return false;
        }
        // The runtime and Vulkan buffer hold the two internal references.
        if (it->second.use_count() <= 2) continue;
        Buffer b = make_registered_output(rt, std::max<uint64_t>(16, align4(next[i].bytes)), next[i].name.c_str());
        if (!b) {
            *why = "The runtime could not allocate a retained device output.";
            discard();
            return false;
        }
        std::memcpy(rt->be->mapped(b), rt->be->mapped(next[i].buffer), size_t(next[i].bytes));
        next[i].buffer = b;
        changed.push_back(i);
    }
    if (changed.empty()) return true;
    std::swap(p.arrays, next);
    std::vector<BindGroup> groups;
    if (!make_groups(rt, p, p.program, &groups, why)) {
        std::swap(p.arrays, next);
        discard();
        return false;
    }
    for (BindGroup g : p.groups) if (g) rt->be->release(g);
    p.groups = std::move(groups);
    for (size_t i : changed) {
        rt->be->release(next[i].buffer);
        rt->output_owners.erase(next[i].buffer.id);
    }
    return true;
}

Buffer output_buffer(caliper_producer* rt, const BufferDesc& desc) {
    return make_registered_output(rt, desc.size, desc.label);
}

caliper_producer_status prepare_inputs(caliper_producer* rt, Prog* p, PassInputs& inputs,
                                       caliper_producer_error* error) {
    auto& be = *rt->be;
    auto& segments = inputs.segments;
    std::string reason;
    for (uint32_t tensor : p->tensors) {
        Import* im = import_of(rt, tensor);
        caliper::device::PoolImport validated;
        if (!im || !im->retained ||
            !rt->storage->resolve(im->retained->view, im->retained->capsule,
                                  be.caps().limits.min_storage_buffer_offset_alignment,
                                  &validated, &reason))
            return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                        "The device input failed its view check: " + reason);
        auto* segment = validated.owner->info().segment.get();
        if (segment && std::find(segments.begin(), segments.end(), segment) == segments.end())
            segments.push_back(segment);
    }
    if (!rt->storage->synchronize(&reason))
        return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                    "The device did not complete its input writes: " + reason);
    if (!rt->storage->collect(&reason))
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused,
                    "The runtime could not retire device output pages: " + reason);
    if (!p->derive && !refresh_outputs(rt, *p, &reason))
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, reason);
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status shader_of(caliper_wgsl_module* mod, const std::string& entry, NativeShader* out,
                                  caliper_producer_error* error) {
    caliper_wgsl_buffer code{};
    caliper_wgsl_error we{};
    const auto status = caliper_wgsl_translate_spirv(mod, entry.c_str(), CALIPER_WGSL_STAGE_COMPUTE, &code, &we);
    if (status != CALIPER_WGSL_OK) {
        const std::string msg = we.message ? we.message : "The SPIR-V writer refused the program.";
        const uint32_t line = we.line, column = we.column;
        caliper_wgsl_error_free(&we);
        return fail(error, CALIPER_PRODUCER_REFUSED, kCompileFailed, msg, line, column);
    }
    if (!code.data || code.size == 0 || code.size > UINT32_MAX || code.size % sizeof(uint32_t)) {
        caliper_wgsl_buffer_free(&code);
        return fail(error, CALIPER_PRODUCER_REFUSED, kCompileFailed, "The shader writer returned invalid SPIR-V bytes.");
    }
    out->spirv.resize(code.size / sizeof(uint32_t));
    std::memcpy(out->spirv.data(), code.data, code.size);
    caliper_wgsl_buffer_free(&code);
    return CALIPER_PRODUCER_OK;
}

}  // namespace

extern "C" {
caliper_producer_status caliper_producer_create(void* device, caliper_producer** out, caliper_producer_error* error) {
    if (!out) return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnavailable, "The out pointer is NULL.");
    *out = nullptr;
    if (device) return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnavailable, "Use the private producer device interface on Linux.");
    auto rt = std::make_unique<caliper_producer>();
    rt->created_ms = now_ms();
    *out = rt.release();
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status caliper_producer_import(caliper_producer* rt, const caliper_producer_tensor* t,
                                                uint32_t* handle, caliper_producer_error* error) {
    if (!rt || !t || !handle) return fail(error, CALIPER_PRODUCER_ARGUMENT, kImportRefused, "A pointer is NULL.");
    *handle = 0;
    if (rt->dead) return refuse_dead(rt, error);
    return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused, "Use the private device tensor interface on Linux.");
}

caliper_producer_status caliper_producer_prepare(void* device, const char* wgsl, size_t wgsl_size, const char* entry,
                                                 caliper_producer_error* error) {
    if (!wgsl) return fail(error, CALIPER_PRODUCER_ARGUMENT, kCompileFailed, "The program has no WGSL source.");
    if (wgsl_size > kSourceBytes)
        return fail(error, CALIPER_PRODUCER_REFUSED, kTooLarge,
                    "The source is " + std::to_string(wgsl_size) + " bytes, above the limit of 65536.");
    (void)device;
    (void)entry;
    return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, "Use the private producer device interface on Linux.");
}

caliper_producer_status caliper_producer_read_output(caliper_producer* rt, uint32_t program, const char* name,
                                                     caliper_producer_output* out, caliper_producer_error* error) {
    (void)rt; (void)program; (void)name;
    if (out) *out = {};
    return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, "Use the retained device output interface on Linux.");
}

size_t caliper_producer_reaping(void) {
    return 0;  // the queue confirms completion before resource retirement
}

caliper_producer_status caliper_producer_read_resource(caliper_producer* rt, uint32_t program, const char* resource,
                                                       caliper_producer_output* out, caliper_producer_error* error) {
    (void)rt; (void)program; (void)resource;
    if (out) *out = {};
    return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, "Use the private resource readback interface on Linux.");
}
}  // extern "C"

namespace caliper_producer_linux {

std::shared_ptr<caliper::device::Allocation> allocate_pool(
    caliper::device::Storage& storage, const std::shared_ptr<caliper_gfx::VulkanDevice>& device,
    uint64_t bytes, std::string* error) {
    auto segment = VulkanPoolSegment::create(device, storage, bytes, error);
    if (!segment) return {};
    if (segment->device() != device->device || !segment->address() || segment->size() < bytes ||
        segment->address() > std::numeric_limits<uint64_t>::max() - segment->size()) {
        *error = "The pool segment does not match its graphics device or allocation size.";
        return {};
    }
    return storage.register_segment(segment->address(), segment->size(), segment, error);
}

caliper_producer_status create(std::shared_ptr<caliper::device::Storage> storage,
                               std::shared_ptr<caliper_gfx::VulkanDevice> device,
                               caliper_producer** out, caliper_producer_error* error) {
    if (!out) return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnavailable, "The out pointer is NULL.");
    *out = nullptr;
    if (!storage || !device || storage->uuid() != device->uuid)
        return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                    "The producer and Vulkan device UUIDs must match.");
    auto runtime = std::make_unique<caliper_producer>();
    std::string why;
    runtime->be = make_vulkan_backend(device, &why);
    if (!runtime->be)
        return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, "The Vulkan backend could not start: " + why);
    runtime->storage = std::move(storage);
    runtime->device = std::move(device);
    runtime->created_ms = now_ms();
    *out = runtime.release();
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status import_tensor(caliper_producer* rt, const char* name, const caliper::device::PoolView& view,
                                      std::shared_ptr<void> capsule, uint32_t* handle,
                                      caliper_producer_error* error) {
    if (handle) *handle = 0;
    if (!rt || !rt->storage || !rt->device || !rt->be || !handle)
        return fail(error, CALIPER_PRODUCER_ARGUMENT, kImportRefused, "The device runtime or handle pointer is absent.");
    if (rt->dead) return refuse_dead(rt, error);
    if (rt->blocked)
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, "The runtime awaits confirmed Vulkan completion.");
    auto retained = std::make_shared<caliper::device::PoolImport>();
    std::string why;
    if (!rt->storage->resolve(view, std::move(capsule),
                              rt->be->caps().limits.min_storage_buffer_offset_alignment,
                              retained.get(), &why))
        return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused, why);
    const auto& allocation = retained->owner->info();
    if (allocation.uuid != rt->device->uuid)
        return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused, "The tensor is on another producer device.");
    caliper::device::ExternalMemory ext;
    if (const auto& segment = allocation.segment) {
        ext = segment->external();
        // The graphics backend validates the buffer's device during import.
    } else {
        ext.kind = ExternalKind::HostMemory;
        ext.handle = allocation.host_base;
    }
    ext.size = allocation.allocation_bytes;
    ext.usage = kStorage;
    ext.allow_copy = false;
    ext.transient = false;
    ext.read_only = true;
    ext.label = "training tensor";
    ext.owner = retained;
    auto imported = rt->be->import_buffer(ext);
    if (!imported.buffer || imported.route != Route::InPlace || imported.bytes_copied != 0) {
        if (imported.buffer) rt->be->release(imported.buffer);
        return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                    "The Vulkan layer refused the device tensor: " + imported.reason);
    }
    Import im;
    im.live = true;
    im.name = name ? name : "";
    im.buffer = imported.buffer;
    im.byte_offset = retained->range.byte_offset;
    im.byte_size = retained->range.logical_bytes;
    im.dtype = view.dtype;
    im.ndim = uint32_t(view.shape.size());
    for (size_t i = 0; i < view.shape.size(); ++i) im.shape[i] = view.shape[i];
    im.retained = std::move(retained);
    rt->imports.push_back(std::move(im));
    *handle = uint32_t(rt->imports.size());
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status read_output(caliper_producer* rt, uint32_t program, const char* name,
                                    Output* output, caliper_producer_error* error) {
    if (!output) return fail(error, CALIPER_PRODUCER_ARGUMENT, kOutputMismatch, "The output pointer is NULL.");
    *output = {};
    if (auto status = read_output_info(rt, program, name, &output->metadata, error)) return status;
    const Prog* p = prog_of(rt, program);
    for (const OutputArray& a : p->arrays) {
        if (a.name != name) continue;
        const auto it = rt->output_owners.find(a.buffer.id);
        if (it == rt->output_owners.end())
            return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch, "The output allocation owner is absent.");
        output->owner = it->second;
        output->device_address = output->owner->info().device_base;
        return CALIPER_PRODUCER_OK;
    }
    return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch, "The output allocation is absent.");
}

caliper_producer_status read_resource(caliper_producer* rt, uint32_t program, const char* name,
                                      Resource* resource, caliper_producer_error* error) {
    if (!resource) return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnknownResource, "The resource pointer is NULL.");
    *resource = {};
    if (auto status = read_resource_info(rt, program, name, &resource->metadata, error)) return status;
    const Prog* p = prog_of(rt, program);
    for (const ResourceSlot& r : p->resources) {
        if (r.id != name || !r.publish) continue;
        const void* data = rt->be->mapped(r.buffer);
        if (!data && resource->metadata.byte_size)
            return fail(error, CALIPER_PRODUCER_REFUSED, kUnknownResource, "The resource has no coherent host mapping.");
        resource->bytes.resize(size_t(resource->metadata.byte_size));
        if (!resource->bytes.empty()) std::memcpy(resource->bytes.data(), data, resource->bytes.size());
        return CALIPER_PRODUCER_OK;
    }
    return fail(error, CALIPER_PRODUCER_REFUSED, kUnknownResource, "The resource is not published.");
}

}  // namespace caliper_producer_linux
