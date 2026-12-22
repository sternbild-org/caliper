// Object buffers and queue retirement for the Metal producer backend.
#import <Foundation/Foundation.h>
#include "compute/device/device_adapter.h"
#include "compute/gfx/metal_backend.h"

namespace {
struct ProducerDevice {
    caliper::device::NativeDevice device;
    void forget_output(uint64_t) {}  // the graphics buffer owns its storage
};

struct NativeShader {
    std::string msl;
    void apply(caliper_gfx::ProgramDesc& desc) const { desc.msl = msl.c_str(); }
};

void* native_buffer(caliper_gfx::Backend& backend, caliper_gfx::Buffer buffer) {
    return caliper_gfx::metal_buffer(backend, buffer);
}
// Command buffer completion reports device loss after submission.
bool lost_at_submit(caliper_gfx::Backend&) { return false; }
void retire_backend(std::unique_ptr<caliper_gfx::Backend> backend) {
    caliper_gfx::destroy_metal_backend_without_wait(std::move(backend));
}
}  // namespace

#define CALIPER_PRODUCER_POOL @autoreleasepool
#include "compute/producer/producer_runtime.inc"

namespace {
bool open_device(caliper_producer* rt, const caliper::device::NativeDevice& device) {
    if (rt->be) return true;
    if (!device.handle) return false;
    rt->device = device;
    rt->be = make_metal_backend(device.handle.get());
    return rt->be != nullptr;
}

const char* no_device_message() {
    return "This machine has no Metal device.";
}

bool ensure_device(caliper_producer* rt) {
    if (rt->be) return true;
    std::string error;
    auto* adapter = caliper::device::select(caliper::device::Export::NativeBuffer, error);
    return adapter && open_device(rt, adapter->native_device(nullptr, nullptr));
}

Buffer output_buffer(caliper_producer* rt, const BufferDesc& bd) {
    auto& be = *rt->be;
    Buffer b = be.create_buffer(bd);
    if (b) {
        if (void* m = be.mapped(b)) std::memset(m, 0, size_t(bd.size));
    }
    return b;
}

caliper_producer_status prepare_inputs(caliper_producer*, Prog*, PassInputs&, caliper_producer_error*) {
    // A published shared object needs no cross-queue ownership transfer.
    return CALIPER_PRODUCER_OK;
}

#if defined(CALIPER_PRODUCER_HAVE_WGSL)
caliper_producer_status shader_of(caliper_wgsl_module* mod, const std::string& entry, NativeShader* out,
                                  caliper_producer_error* error) {
    caliper_wgsl_buffer code{};
    caliper_wgsl_error we{};
    const auto status = caliper_wgsl_translate_msl(mod, entry.c_str(), CALIPER_WGSL_STAGE_COMPUTE, &code, &we);
    if (status != CALIPER_WGSL_OK) {
        const std::string msg = we.message ? we.message : "The MSL writer refused the program.";
        const uint32_t line = we.line, column = we.column;
        caliper_wgsl_error_free(&we);
        return fail(error, CALIPER_PRODUCER_REFUSED, kCompileFailed, msg, line, column);
    }
    out->msl.assign(reinterpret_cast<const char*>(code.data), code.size);
    caliper_wgsl_buffer_free(&code);
    return CALIPER_PRODUCER_OK;
}

#endif
}  // namespace

extern "C" {
caliper_producer_status caliper_producer_create(void* device, caliper_producer** out, caliper_producer_error* error) {
    if (!out) return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnavailable, "The out pointer is NULL.");
    *out = nullptr;
    CALIPER_PRODUCER_POOL {
        auto rt = std::make_unique<caliper_producer>();
        rt->created_ms = now_ms();
        if (device) {
            std::string reason;
            auto* provider = caliper::device::select(caliper::device::Export::NativeBuffer, reason);
            if (!provider) return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, reason);
            auto d = provider->native_device(device, nullptr);
            if (!d.handle)
                return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnavailable, "The device is not an MTLDevice.");
            if (!open_device(rt.get(), d))
                return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable,
                            "The graphics layer could not open a Metal backend on the device.");
        }
        *out = rt.release();
    }
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status caliper_producer_import(caliper_producer* rt, const caliper_producer_tensor* t,
                                                uint32_t* handle, caliper_producer_error* error) {
    if (!rt || !t || !handle) return fail(error, CALIPER_PRODUCER_ARGUMENT, kImportRefused, "A pointer is NULL.");
    *handle = 0;
    if (rt->dead) return refuse_dead(rt, error);
    const std::string name = t->name ? t->name : "";
    CALIPER_PRODUCER_POOL {
        std::string reason;
        auto* provider = caliper::device::select(caliper::device::Export::NativeBuffer, reason);
        if (!provider) return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, reason);
        auto& adapter = *provider;
        auto native = adapter.native_device(nullptr, t->buffer);
        if (!t->buffer || !native.handle)
            return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                        "The tensor " + name + " has no importable buffer.");
        if (!open_device(rt, native))
            return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable,
                        "The graphics layer could not open a Metal backend on the tensor's device.");
        if (native.identity != rt->device.identity)
            return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                        "The tensor " + name + " is on another device than the runtime.");
        if (t->ndim > CALIPER_PRODUCER_MAX_DIMS || t->dtype > CALIPER_PRODUCER_U16 || t->byte_size == 0)
            return fail(error, CALIPER_PRODUCER_ARGUMENT, kImportRefused,
                        "The tensor " + name + " has no bytes, too many dimensions or an unknown type.");
        const uint64_t end = t->byte_offset + t->byte_size;
        auto view = adapter.wrap_tensor({caliper::device::dlpack_type(adapter.kind()), 0,
                                         t->buffer, t->byte_offset, t->byte_size, {}}, reason);
        if (!view || end < t->byte_offset)
            return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                        "The buffer of the tensor " + name + " is shorter than the tensor.");
        // A derive half binds a tensor of u8 or u16 elements in whole words: its bytes rounded up to a
        // word must lie in its buffer, as they do in a framework's storage, whose sizes are rounded.
        if (align4(end) > view->memory.size)
            return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                        "The tensor " + name + " ends inside the last word of its buffer, thus it cannot be bound "
                        "in whole words.");
        const uint32_t align = rt->be->caps().limits.min_storage_buffer_offset_alignment;
        if (align && t->byte_offset % align)
            return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                        "The tensor " + name + " starts at byte " + std::to_string(t->byte_offset) +
                            " of its storage, which is not a multiple of " + std::to_string(align) + ".");
        auto ext = view->memory;
        ext.size = align4(end);  // shader storage binds complete words
        ext.usage = kStorage;
        ext.allow_copy = false;   // in place, or refused: never a copy of a training tensor
        ext.read_only = true;     // the layer refuses it in a read_write binding
        ext.label = "training tensor";
        ImportResult r = rt->be->import_buffer(ext);
        if (!r.buffer || r.route != Route::InPlace || r.bytes_copied != 0) {
            if (r.buffer) rt->be->release(r.buffer);
            return fail(error, CALIPER_PRODUCER_IMPORT_REFUSED, kImportRefused,
                        "The layer refused the import of " + name + ": " + r.reason);
        }
        Import im;
        im.live = true;
        im.name = name;
        im.buffer = r.buffer;
        im.byte_offset = t->byte_offset;
        im.byte_size = t->byte_size;
        im.dtype = t->dtype;
        im.ndim = t->ndim;
        for (uint32_t i = 0; i < t->ndim; ++i) im.shape[i] = t->shape[i];
        rt->imports.push_back(std::move(im));
        *handle = uint32_t(rt->imports.size());
    }
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status caliper_producer_prepare(void* device, const char* wgsl, size_t wgsl_size, const char* entry,
                                                 caliper_producer_error* error) {
    if (!wgsl) return fail(error, CALIPER_PRODUCER_ARGUMENT, kCompileFailed, "The program has no WGSL source.");
    if (wgsl_size > kSourceBytes)
        return fail(error, CALIPER_PRODUCER_REFUSED, kTooLarge,
                    "The source is " + std::to_string(wgsl_size) + " bytes, above the limit of 65536.");
#if !defined(CALIPER_PRODUCER_HAVE_WGSL)
    (void)device;
    (void)entry;
    return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kCompilerUnavailable,
                "This build of the runtime has no WGSL compiler, so a program cannot run.");
#else
    CALIPER_PRODUCER_POOL {
        std::string reason;
        auto* provider = caliper::device::select(caliper::device::Export::NativeBuffer, reason);
        if (!provider) return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, reason);
        auto dev = provider->native_device(device, nullptr);
        if (!dev.handle) return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, no_device_message());
        ModuleOwner owner(nullptr, &caliper_wgsl_module_destroy);
        std::string name;
        NativeShader native_shader;
        uint32_t wg[3] = {1, 1, 1};
        if (caliper_producer_status s = open_module(std::string(wgsl, wgsl_size), entry, &owner, &name, wg, error))
            return s;
        if (caliper_producer_status s = shader_of(owner.get(), name, &native_shader, error)) return s;
        std::string why;
        const char* entries[1] = {name.c_str()};
        if (!metal_precompile(dev.handle.get(), native_shader.msl.c_str(), entries, 1, false, &why))
            return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, "The Metal compiler refused the program: " + why);
    }
    return CALIPER_PRODUCER_OK;
#endif
}

caliper_producer_status caliper_producer_read_output(caliper_producer* rt, uint32_t program, const char* name,
                                                     caliper_producer_output* out, caliper_producer_error* error) {
    return read_output_info(rt, program, name, out, error);
}

size_t caliper_producer_reaping(void) {
    return metal_backends_reaping();
}

caliper_producer_status caliper_producer_read_resource(caliper_producer* rt, uint32_t program, const char* resource,
                                                       caliper_producer_output* out, caliper_producer_error* error) {
    return read_resource_info(rt, program, resource, out, error);
}
}  // extern "C"
