// The producer on CUDA. Each program is a kernel in the context of the script,
// and it reads each tensor at its own address. The outputs live in registered
// pages, which the kernel and the host both address.
#include "compute/gfx/cuda_backend.h"
#include "compute/producer/producer_linux.h"

namespace {
struct ProducerDevice {
    std::shared_ptr<caliper::device::Storage> storage;
    std::shared_ptr<caliper::device::Kernels> kernels;
};

struct NativeShader {
    static constexpr bool kOwnBindings = true;  // the kernel has one argument for each buffer that it uses
    std::string cuda;
    void apply(caliper_gfx::ProgramDesc& desc) const { desc.cuda = cuda.c_str(); }
};

void* native_buffer(caliper_gfx::Backend&, caliper_gfx::Buffer) {
    // ABI 6 accepts object buffers only. Linux exports a retained allocation.
    return nullptr;
}
using caliper_producer_linux::kAfterLoss;
void retire_backend(std::unique_ptr<caliper_gfx::Backend> backend) { backend.reset(); }
}  // namespace

#define CALIPER_PRODUCER_POOL
#include "compute/producer/producer_runtime.inc"

namespace {
const char* no_device_message() {
    return "The runtime has no CUDA device.";
}

bool ensure_device(caliper_producer* rt) {
    return rt->be != nullptr;
}

Buffer output_buffer(caliper_producer* rt, const BufferDesc& desc) {
    return rt->be->create_buffer(desc);  // the storage gives pages of zeros
}

// A retained output keeps its pages through the caller's final device read. A new run receives
// separate pages and preserves the previous buffer state before the shader updates it.
bool refresh_outputs(caliper_producer* rt, Prog& p, std::string* why) {
    auto next = p.arrays;
    std::vector<size_t> changed;
    auto discard = [&] {
        for (size_t i : changed) rt->be->release(next[i].buffer);
    };
    for (size_t i = 0; i < next.size(); ++i) {
        // The backend and this call hold the two internal references.
        const auto pages = cuda_allocation(*rt->be, next[i].buffer);
        if (pages.use_count() <= 2) continue;
        BufferDesc desc;
        desc.size = std::max<uint64_t>(16, align4(next[i].bytes));
        desc.usage = kStorage | kCopySrc;
        desc.host_visible = true;
        desc.label = next[i].name.c_str();
        const Buffer b = output_buffer(rt, desc);
        if (!b) {
            *why = "The runtime could not allocate a retained device output: " + rt->be->last_error();
            discard();
            return false;
        }
        std::memcpy(rt->be->mapped(b), pages->info().host_base, size_t(next[i].bytes));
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
    discard();  // after the swap, `next` holds the retained buffers
    return true;
}

caliper_producer_status prepare_inputs(caliper_producer* rt, Prog* p, caliper_producer_error* error) {
    std::string reason;
    // The complete wait covers a write on each stream of the script. It also
    // returns a fault that the script itself caused, which is not one of the program.
    if (!rt->storage->synchronize(&reason)) {
        stop_all(rt, kDeviceLost);
        return fail(error, CALIPER_PRODUCER_DEVICE_LOST, kDeviceLost,
                    "The CUDA device failed before a pass started: " + reason + " " + kAfterLoss);
    }
    for (uint32_t tensor : p->tensors) {
        const Import* im = import_of(rt, tensor);
        caliper::device::ViewRange range;
        if (!im || !rt->storage->resolve(im->retained->view, &range, &reason))
            return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                        "The device input failed its view check: " + reason);
    }
    if (!rt->storage->collect(&reason))
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused,
                    "The runtime could not retire device output pages: " + reason);
    if (!p->derive && !refresh_outputs(rt, *p, &reason))
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, reason);
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status shader_of(ProducerDevice& device, caliper_wgsl_module* mod, const std::string& entry,
                                  NativeShader* out, caliper_producer_error* error) {
    caliper_wgsl_buffer text{};
    caliper_wgsl_error we{};
    if (caliper_wgsl_translate_cuda(mod, entry.c_str(), &text, &we) != CALIPER_WGSL_OK)
        return wgsl_refused(we, "The CUDA writer refused the program.", error);
    out->cuda.assign(reinterpret_cast<const char*>(text.data), text.size);
    caliper_wgsl_buffer_free(&text);
    std::string why;
    switch (device.kernels->compile(out->cuda, why)) {
        case caliper::device::KernelStatus::Done: return CALIPER_PRODUCER_OK;
        case caliper::device::KernelStatus::Unavailable:
            return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, why);
        default: return fail(error, CALIPER_PRODUCER_REFUSED, kCompileFailed, why);
    }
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

caliper_producer_status create(std::shared_ptr<caliper::device::Storage> storage,
                               std::shared_ptr<caliper::device::Kernels> kernels,
                               caliper_producer** out, caliper_producer_error* error) {
    if (!out) return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnavailable, "The out pointer is NULL.");
    *out = nullptr;
    if (!storage || !kernels)
        return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnavailable, "The producer needs storage and kernels of one device.");
    auto runtime = std::make_unique<caliper_producer>();
    runtime->be = make_cuda_backend(storage, kernels);
    runtime->storage = std::move(storage);
    runtime->kernels = std::move(kernels);
    runtime->created_ms = now_ms();
    *out = runtime.release();
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status prepare(std::shared_ptr<caliper::device::Kernels> kernels, const std::string& wgsl,
                                const char* entry, caliper_producer_error* error) {
    if (wgsl.size() > kSourceBytes)
        return fail(error, CALIPER_PRODUCER_REFUSED, kTooLarge,
                    "The source is " + std::to_string(wgsl.size()) + " bytes, above the limit of 65536.");
    ModuleOwner owner(nullptr, &caliper_wgsl_module_destroy);
    std::string name;
    uint32_t wg[3] = {1, 1, 1};
    if (auto status = open_module(wgsl, entry, &owner, &name, wg, error)) return status;
    if (auto status = keep_entry(wgsl, name, &owner, error)) return status;
    ProducerDevice device{nullptr, std::move(kernels)};
    NativeShader shader;
    return shader_of(device, owner.get(), name, &shader, error);
}

caliper_producer_status import_tensor(caliper_producer* rt, const char* name, const caliper::device::TensorView& view,
                                      std::shared_ptr<void> capsule, uint32_t* handle,
                                      caliper_producer_error* error) {
    if (!rt || !handle || !rt->be || !capsule)
        return fail(error, CALIPER_PRODUCER_ARGUMENT, kImportRefused, "The device runtime, the tensor or the handle pointer is absent.");
    *handle = 0;
    if (rt->dead) return refuse_dead(rt, error);
    auto retained = std::make_shared<caliper::device::TensorImport>();
    std::string why;
    if (!rt->storage->resolve(view, &retained->range, &why))
        return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused, why);
    retained->capsule = std::move(capsule);
    retained->view = view;
    caliper::device::ExternalMemory ext;
    ext.kind = ExternalKind::DeviceAddress;
    ext.handle = reinterpret_cast<void*>(uintptr_t(retained->range.address));
    ext.size = retained->range.binding_bytes;
    ext.usage = kStorage;
    ext.allow_copy = false;   // in place, or refused: never a copy of a training tensor
    ext.read_only = true;     // the layer refuses it in a read_write binding
    ext.label = "training tensor";
    ext.owner = retained;
    const auto imported = rt->be->import_buffer(ext);
    if (!imported.buffer)
        return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                    "The layer refused the device tensor: " + imported.reason);
    Import im;
    im.live = true;
    im.name = name ? name : "";
    im.buffer = imported.buffer;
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
        output->owner = cuda_allocation(*rt->be, a.buffer);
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
