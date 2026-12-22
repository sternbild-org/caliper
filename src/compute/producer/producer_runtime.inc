// Shared producer runtime (caliper_producer.h, design/gpu-programs.md,
// design/producer-runtime.md): the graphics layer without a window on the
// device of the script's tensors, with its own command queue. It imports each
// tensor in place with the layer's read_only flag, checks a program with the
// sandbox of caliper_builder_programs and its own binder, translates it with
// caliper-wgsl, and runs one submit for each due program, waited for before
// caliper_producer_run() returns.
//
// Without the caliper-wgsl library, caliper_producer_compile() answers
// CALIPER_PRODUCER_UNSUPPORTED with program.compiler_unavailable. Without the
// sandbox library (a build without the builder), the runtime's own checks
// below still hold the read-only rule, the limits and the bindings.
#include "protocol/limits.gen.h"
#include "compute/producer/caliper_producer.h"
#include "compute/producer/caliper_producer_derive.h"

#include "protocol/caliper_codes.gen.h"
#include "compute/gfx/gfx.h"
#include "compute/device/device_adapter.h"
#include "compute/device/storage.h"

#if defined(CALIPER_PRODUCER_HAVE_WGSL)
#include <caliper/wgsl.h>
#endif
#if defined(CALIPER_PRODUCER_HAVE_SANDBOX)
#include <compute/programs/pieces.h>
#include <compute/programs/sandbox.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace caliper_gfx;

namespace {

// ---- codes and limits (design/gpu-programs.md; the same strings and numbers as
// compute/programs/sandbox.h and blueprint/program.h, which a build without the
// builder lacks)
constexpr const char* kTooLarge = caliper_codes::kProgramTooLarge;
constexpr const char* kCompileFailed = caliper_codes::kProgramCompileFailed;
constexpr const char* kNoEntry = caliper_codes::kProgramNoEntry;
constexpr const char* kBindingUndeclared = caliper_codes::kProgramBindingUndeclared;
constexpr const char* kWritesInput = caliper_codes::kProgramWritesInput;
constexpr const char* kOutputMismatch = caliper_codes::kProgramOutputMismatch;
constexpr const char* kOverLimits = caliper_codes::kProgramOverLimits;
constexpr const char* kCompilerUnavailable = caliper_codes::kProgramCompilerUnavailable;
constexpr const char* kUnknownInput = caliper_codes::kProgramUnknownInput;
constexpr const char* kImportRefused = caliper_codes::kProgramImportRefused;
constexpr const char* kOverMemory = caliper_codes::kProgramOverMemory;
constexpr const char* kLayerRefused = caliper_codes::kProgramLayerRefused;
constexpr const char* kDeviceLost = caliper_codes::kProgramDeviceLost;
constexpr const char* kUnavailable = caliper_codes::kProgramUnavailable;
constexpr const char* kParamsMismatch = caliper_codes::kProgramParamsMismatch;
// The derive half of a piece (design/programmable-graphics.md, Check Codes); the same strings
// as caliper_builder/programs/pieces.h.
constexpr const char* kBadManifest = caliper_codes::kPieceBadManifest;
constexpr const char* kBadBinding = caliper_codes::kPieceBadBinding;
constexpr const char* kBadResource = caliper_codes::kProgramBadResource;
constexpr const char* kBadLayout = caliper_codes::kProgramBadLayout;
constexpr const char* kBadPass = caliper_codes::kProgramBadPass;
constexpr const char* kUnknownResource = caliper_codes::kProgramUnknownResource;
constexpr const char* kEntryStage = caliper_codes::kProgramEntryStage;
constexpr const char* kBindingNotAllowed = caliper_codes::kProgramBindingNotAllowed;
constexpr const char* kOverWebLimits = caliper_codes::kProgramOverWebLimits;
constexpr const char* kWorkgroupMemory = caliper_codes::kProgramWorkgroupMemory;
// The storage buffers that one derive pass binds, WebGPU's maxStorageBuffersPerShaderStage.
constexpr uint32_t kPassStorageMax = caliper_limits::kWgslStageStorageBuffersMax;
constexpr size_t kParamsMax = caliper_limits::kProgramParamsMax;

constexpr size_t kSourceBytes = caliper_limits::kProgramSourceMax;
constexpr size_t kInputs = caliper_limits::kProgramMaxInputs;
constexpr uint32_t kMaxCount = caliper_limits::kProgramGeometryMaxCount;
constexpr uint32_t kPixelsSide = caliper_limits::kProgramSideMax;
constexpr double kTimeMsMax = caliper_limits::kProgramTimeMsMax.count();
constexpr uint64_t kMemoryMax = uint64_t(caliper_limits::kProgramMemoryMbMax) << 20;
[[maybe_unused]] constexpr uint32_t kWorkgroupInvocations = caliper_limits::kWgslWorkgroupInvocationsMax;
constexpr uint32_t kWorkgroupsPerDimension = caliper_limits::kProgramWorkgroupsMax;
constexpr uint32_t kFrameBytes = 32;
// The derive half: its limits (blueprint/piece.h, piece_limits) and the bytes of a composed module,
// the header with the lib modules, common.wgsl and derive.wgsl of 64 KiB each.
constexpr size_t kDerivePasses = caliper_limits::kPieceMaxDerivePasses;
constexpr size_t kResources = caliper_limits::kWireResourceMaxCount;
constexpr size_t kFields = caliper_limits::kPieceMaxFields;
constexpr uint32_t kResourceCountMax = caliper_limits::kPieceBufferCountMax;   // blueprint/piece.h, kCountMax
constexpr uint32_t kTextureSideMax = caliper_limits::kWireResourceSideMax;   // blueprint/piece.h, kTextureSideMax: WebGPU's default
constexpr uint32_t kStrideMax = caliper_limits::kWireResourceStrideMax;
constexpr uint64_t kResourceBytesMax = caliper_limits::kPiecePrivateResourceBytes;            // a private resource
constexpr uint64_t kPublishedResourceBytesMax = caliper_limits::kWireResourceVersionMaxBytes;  // blueprint/piece.h, kPublishedResourceBytesMax
constexpr uint64_t kPublishedTextureBytesMax = caliper_limits::kWireResourceTextureVersionMaxBytes;   // blueprint/piece.h, kPublishedTextureBytesMax
constexpr size_t kCommonBytes = 9 * kSourceBytes;
[[maybe_unused]] constexpr size_t kComposedBytes = 16 * kSourceBytes;   // used only with the sandbox and the compiler

#if defined(CALIPER_PRODUCER_HAVE_SANDBOX)
namespace pl = caliper_builder::blueprint::program_limits;
static_assert(kSourceBytes == pl::kProgramSourceBytes && kInputs == pl::kInputs && kMaxCount == pl::kMaxCount &&
                  kPixelsSide == pl::kPixelsSide && kWorkgroupInvocations == pl::kWorkgroupInvocations &&
                  kFrameBytes == pl::kFrameUniformBytes,
              "the runtime's limits are those of blueprint/program.h");
#endif

// The uniform `caliper` (design/gpu-programs.md, Frame Uniform).
struct CaliperFrame {
    uint32_t step, pass_index, max_count, width, height;
    float time_s;
    uint32_t every, pad;
};
static_assert(sizeof(CaliperFrame) == kFrameBytes, "CaliperFrame is 32 bytes");

double now_ms() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

char* dup_text(const std::string& s) {
    char* p = static_cast<char*>(std::malloc(s.size() + 1));
    if (p) std::memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

caliper_producer_status fail(caliper_producer_error* e, caliper_producer_status s, const char* code,
                             const std::string& message, uint32_t line = 0, uint32_t column = 0) {
    if (e) {   // the caller frees an earlier message (caliper_producer_error_free)
        e->status = s;
        e->code = code;
        e->line = line;
        e->column = column;
        e->message = dup_text(message);
    }
    return s;
}

// A static copy of a sandbox code: the error's code is never freed.
[[maybe_unused]] const char* static_code(const std::string& code) {
    static const char* const kKnown[] = {
        kTooLarge, kCompileFailed, kNoEntry, kBindingUndeclared, kWritesInput, kOutputMismatch, kOverLimits,
        kCompilerUnavailable, kUnknownInput, kImportRefused, kOverMemory, kLayerRefused,
        kDeviceLost, kUnavailable, kParamsMismatch, caliper_codes::kProgramDirectiveNotAllowed,
        caliper_codes::kProgramNeedsReview, kBadManifest, kBadBinding, kBadResource, kBadLayout, kBadPass,
        kUnknownResource, kEntryStage, kBindingNotAllowed, caliper_codes::kProgramReservedName,
        caliper_codes::kPieceUnknownImport, kOverWebLimits, kWorkgroupMemory};
    for (const char* k : kKnown)
        if (code == k) return k;
    return caliper_codes::kProgramCompileFailed;
}

uint64_t align4(uint64_t n) { return (n + 3) & ~uint64_t(3); }

// The name of an imported tensor's dtype as a piece's dtype names it, or nullptr for a type that no
// tensor input reads (f16, bf16, i64).
const char* dtype_name(uint32_t dtype) {
    switch (dtype) {
        case CALIPER_PRODUCER_F32: return "f32";
        case CALIPER_PRODUCER_I32: return "i32";
        case CALIPER_PRODUCER_U32: return "u32";
        case CALIPER_PRODUCER_U8: return "u8";
        case CALIPER_PRODUCER_U16: return "u16";
        default: return nullptr;
    }
}

// The bytes of one element of an imported tensor's dtype, 0 for an unknown one.
uint32_t dtype_bytes(uint32_t dtype) {
    switch (dtype) {
        case CALIPER_PRODUCER_U8: return 1;
        case CALIPER_PRODUCER_F16: case CALIPER_PRODUCER_BF16: case CALIPER_PRODUCER_U16: return 2;
        case CALIPER_PRODUCER_F32: case CALIPER_PRODUCER_I32: case CALIPER_PRODUCER_U32: return 4;
        case CALIPER_PRODUCER_I64: return 8;
        default: return 0;
    }
}

enum class Kind { Storage, Uniform, Other };

struct Bound {   // one binding of the reflection, neutral of caliper-wgsl's header
    uint32_t group = 0, binding = 0, msl_index = 0;
    Kind kind = Kind::Other;
    bool read = false, write = false;
    uint64_t size = 0;
    std::string name;
};

struct Import {
    std::shared_ptr<caliper::device::PoolImport> retained;
    bool live = false;
    std::string name;
    Buffer buffer;
    uint64_t byte_offset = 0, byte_size = 0;
    uint32_t dtype = CALIPER_PRODUCER_F32;
    uint32_t ndim = 0;
    int64_t shape[CALIPER_PRODUCER_MAX_DIMS] = {};
};

struct OutputArray {
    std::string name;
    Buffer buffer;
    uint32_t words = 1;
    uint64_t bytes = 0;
};

// One field of the uniform `params`: its name, its type (0 f32, 1 i32, 2 u32,
// as sandbox.h's ParamType) and its value now.
struct ParamSlot {
    std::string name;
    uint32_t type = 0;
    double value = 0;
};

// One resource of a derive program (design/programmable-graphics.md, Resources): its buffer in
// shared storage, which keeps its contents between runs, and the counter of a counted buffer.
struct ResourceSlot {
    std::string id;
    uint32_t kind = CALIPER_PRODUCER_RESOURCE_BUFFER;
    uint32_t count = 0;      // elements of a buffer, the most texels of a texture
    uint32_t stride = 0;     // bytes of one element; 4 for a texture and a narrow buffer, one word
    uint32_t per_word = 1;   // narrow elements in a word: 4 for u8, 2 for u16
    bool counted = false, publish = true, clear = false;
    Buffer buffer, counter;
    uint64_t bytes = 0;
    uint32_t valid = 0;      // min(counter, count) after the last run, else count; a texture's texels
    // A texture: its format, its largest sides, the host-visible <id>_size that the derive half writes,
    // and the size of the last run's version (0 by 0 for a version without texels).
    bool r8 = false;
    uint32_t width = 0, height = 0;
    Buffer size;
    uint32_t version_width = 0, version_height = 0;
};

// One compute pass of a derive program: a program and a pipeline for its entry point, compiled
// from the module that keeps only that entry point, thus it binds only what the entry point uses
// (at most kPassStorageMax storage buffers), with the Metal indices and the sizes buffer of that
// program alone.
struct DerivePassSlot {
    std::string entry;
    Program program;
    Pipeline pipeline;
    std::vector<BindGroup> groups;
    std::vector<Bound> bound;          // the bindings of this pass's module
    bool frame = false;                // binds the uniform `caliper` with its dynamic offset
    uint32_t dispatch[3] = {1, 1, 1};
};

struct Prog {
    bool live = false;
    bool derive = false;               // the derive half of a piece: passes and resources
    std::vector<ResourceSlot> resources;
    std::vector<DerivePassSlot> passes;
    Buffer shapes;                     // derive: the uniform `shapes`, host-visible; null without tensors
    std::string id;
    uint32_t kind = CALIPER_PRODUCER_GEOMETRY;
    uint32_t max_count = 0, width = 0, height = 0;
    uint64_t tensor_elements = 0;      // tensor only: the elements of `out`
    std::vector<ParamSlot> params;     // the fields of struct Params, in struct order
    Buffer params_buffer;              // the uniform `params`, host-visible; null without params
    std::vector<OutputArray> arrays;   // geometry arrays, the one array "pixels", or "out"
    Buffer count;                      // geometry only
    Program program;
    Pipeline pipeline;
    std::vector<BindGroup> groups;     // indexed by group number
    bool frame = false;                // binds the uniform `caliper` from the frame's arena
    uint32_t dispatch[3] = {1, 1, 1};
    std::vector<uint32_t> tensors;     // the import handles it binds
    std::vector<Bound> bound;          // the reflection's bindings, for the bind groups
    std::vector<std::pair<std::string, uint32_t>> inputs;   // WGSL variable, import handle
    std::vector<std::string> unbound;  // derive: optional tensor inputs without a tensor
    std::vector<std::string> typed;    // derive: the typed inputs (u8, u16 or several types), in order, whose
                                       // element count follows the shapes of all tensor inputs in `shapes`
    Buffer placeholder;                // derive: the 16 zero bytes that an unbound input binds
    double time_limit_ms = 0.0;        // the stated limits.time_ms, 0 without one: a wish for the
                                       // program's rate, which the library keeps (never a stop)
    uint64_t memory_bytes = 0;
    uint32_t state = CALIPER_PRODUCER_COMPILED;
    uint64_t runs = 0;
    int64_t last_step = -1;
    double last_pass_ms = -1.0;
    uint32_t valid = 0;                // min(count, max_count) after the last pass
    const char* stop_code = nullptr;
    bool output_failed = false;       // the last command buffer may have written partial output
    uint64_t failed_passes = 0;        // passes whose command buffer the driver ended with an error
    std::string last_failure;          // the text of the last one; empty when none
};

}  // namespace

namespace {

// Writes the values of `p`'s params into its uniform buffer, 4 bytes each in
// struct order: f32, or i32 and u32 rounded and clamped (sandbox.h,
// pack_params()). The pass that reads them has completed, because a pass
// waits before it returns.
void write_params(Backend& be, const Prog& p) {
    auto* m = static_cast<uint8_t*>(be.mapped(p.params_buffer));
    if (!m) return;
    for (size_t i = 0; i < p.params.size(); ++i) {
        const ParamSlot& s = p.params[i];
        uint32_t bits = 0;
        if (s.type == 0) {
            const float f = float(s.value);
            std::memcpy(&bits, &f, 4);
        } else if (s.type == 1) {
            const int32_t n = int32_t(std::llround(std::clamp(s.value, -2147483648.0, 2147483647.0)));
            std::memcpy(&bits, &n, 4);
        } else {
            bits = uint32_t(std::llround(std::clamp(s.value, 0.0, 4294967295.0)));
        }
        std::memcpy(m + i * 4, &bits, 4);
    }
}

}  // namespace

struct caliper_producer : ProducerDevice {
    bool blocked = false;  // no further submission after an unconfirmed queue transfer
    std::unique_ptr<Backend> be;
    std::vector<Import> imports;   // handle = index + 1
    std::vector<Prog> programs;    // handle = index + 1
    double created_ms = 0;
    const char* dead = nullptr;    // the code that stopped every program after a lost device
};

namespace {

const char* no_device_message();
bool ensure_device(caliper_producer* rt);
Buffer output_buffer(caliper_producer* rt, const BufferDesc& desc);

// The graphics queue must acquire each distinct segment once, then release
// the acquired prefix in reverse order even if the next acquire fails.
struct PassInputs {
    std::vector<caliper::device::PoolSegment*> segments;
    size_t acquired = 0;

    bool release(std::string& reason) {
        bool ok = true;
        while (acquired)
            if (!segments[--acquired]->release(&reason)) ok = false;
        return ok;
    }

    bool acquire(std::string& reason) {
        while (acquired < segments.size()) {
            if (!segments[acquired]->acquire(&reason)) {
                release(reason);
                return false;
            }
            ++acquired;
        }
        return true;
    }
};

caliper_producer_status prepare_inputs(caliper_producer*, Prog*, PassInputs&, caliper_producer_error*);

Import* import_of(caliper_producer* rt, uint32_t h) {
    if (h == 0 || h > rt->imports.size() || !rt->imports[h - 1].live) return nullptr;
    return &rt->imports[h - 1];
}

Prog* prog_of(caliper_producer* rt, uint32_t h) {
    if (h == 0 || h > rt->programs.size() || !rt->programs[h - 1].live) return nullptr;
    return &rt->programs[h - 1];
}

// The bytes of a program's uniform `params`: 4 for each field, padded to 16, at least 16.
uint64_t params_bytes(const Prog& p) {
    return std::max<uint64_t>(16, ((p.params.size() * 4 + 15) / 16) * 16);
}

// The bind groups of a program from its bindings, its inputs' imports, its params and its
// outputs. On a failure the groups made so far are released and *what names the one that failed.
// The bind groups of `program` over `bound`, the bindings of its module: the program's own, or
// those of one derive pass when given.
bool make_groups(caliper_producer* rt, const Prog& p, Program program, std::vector<BindGroup>* out,
                 std::string* what, const std::vector<Bound>* pass_bound = nullptr) {
    Backend& be = *rt->be;
    const std::vector<Bound>& bound = pass_bound ? *pass_bound : p.bound;
    uint32_t groups = 0;
    for (const Bound& b : bound) groups = std::max(groups, b.group + 1);
    if (groups > kMaxBindGroups) { *what = "bind groups: a program uses groups 0 to 3"; return false; }
    std::vector<BindGroup> made(groups, BindGroup{});
    auto undo = [&] {
        for (BindGroup g : made)
            if (g) be.release(g);
    };
    const std::string label = "program " + p.id;
    for (uint32_t g = 0; g < groups; ++g) {
        BindGroupDesc gd;
        gd.program = program;
        gd.group = g;
        gd.label = label.c_str();
        for (const Bound& b : bound) {
            if (b.group != g) continue;
            if (gd.entry_count >= kMaxBindingsPerGroup) {
                undo();
                *what = "bind group: at most 8 bindings in a group";
                return false;
            }
            BindEntry& e = gd.entries[gd.entry_count++];
            e.binding = b.binding;
            const auto in = std::find_if(p.inputs.begin(), p.inputs.end(),
                                         [&](const auto& x) { return x.first == b.name; });
            if (in != p.inputs.end() && in->second == 0 && p.placeholder) {
                e.buffer = p.placeholder;   // an optional input left unbound: 16 zero bytes
                e.size = 16;
            } else if (in != p.inputs.end()) {
                const Import* im = import_of(rt, in->second);
                if (!im) {
                    undo();
                    *what = "bind group " + std::to_string(g) + ": the input " + b.name + " has no import";
                    return false;
                }
                e.buffer = im->buffer;
                e.offset = im->byte_offset;
                e.size = align4(im->byte_size);
            } else if (b.name == "caliper") {
                e.buffer = kArena;
            } else if (b.name == "params" && p.params_buffer) {
                e.buffer = p.params_buffer;
                e.size = params_bytes(p);
            } else if (p.derive && b.name == "shapes" && p.shapes) {
                e.buffer = p.shapes;
            } else if (p.derive) {
                // Before the one-pass names: `count` is a valid id of a derive resource.
                for (const ResourceSlot& r : p.resources) {
                    if (r.id == b.name) {
                        e.buffer = r.buffer;
                        e.size = align4(r.bytes);
                    }
                    else if (r.counted && r.id + "_count" == b.name) e.buffer = r.counter;
                    else if (r.size && r.id + "_size" == b.name) e.buffer = r.size;
                }
            } else if (b.name == "count") {
                e.buffer = p.count;
            } else {
                for (const OutputArray& a : p.arrays)
                    if (a.name == b.name) {
                        e.buffer = a.buffer;
                        e.size = align4(a.bytes);
                    }
            }
        }
        if (gd.entry_count == 0) continue;
        made[g] = be.create_bind_group(gd);
        if (!made[g]) {
            undo();
            *what = "bind group " + std::to_string(g);
            return false;
        }
    }
    *out = std::move(made);
    return true;
}

void free_prog(caliper_producer* rt, Prog& p) {
    if (!rt->be) return;
    for (BindGroup g : p.groups)
        if (g) rt->be->release(g);
    p.groups.clear();
    if (p.pipeline) rt->be->release(p.pipeline);
    if (p.program) rt->be->release(p.program);
    for (OutputArray& a : p.arrays) {
        if (a.buffer) rt->be->release(a.buffer);
        rt->forget_output(a.buffer.id);
    }
    p.arrays.clear();
    for (DerivePassSlot& d : p.passes) {
        for (BindGroup g : d.groups)
            if (g) rt->be->release(g);
        if (d.pipeline) rt->be->release(d.pipeline);
        if (d.program) rt->be->release(d.program);
    }
    p.passes.clear();
    for (ResourceSlot& r : p.resources) {
        if (r.buffer) rt->be->release(r.buffer);
        if (r.counter) rt->be->release(r.counter);
        if (r.size) rt->be->release(r.size);
    }
    p.resources.clear();
    if (p.shapes) rt->be->release(p.shapes);
    p.shapes = {};
    if (p.placeholder) rt->be->release(p.placeholder);
    p.placeholder = {};
    if (p.count) rt->be->release(p.count);
    rt->forget_output(p.count.id);
    if (p.params_buffer) rt->be->release(p.params_buffer);
    p.pipeline = {};
    p.program = {};
    p.count = {};
    p.params_buffer = {};
}

void stop(Prog& p, const char* code) {
    if (p.state == CALIPER_PRODUCER_STOPPED) return;
    p.state = CALIPER_PRODUCER_STOPPED;
    p.stop_code = code;
}

// A lost device: every program stops, and the imports are released.
void stop_all(caliper_producer* rt, const char* code) {
    rt->dead = code;
    for (Prog& p : rt->programs)
        if (p.live) stop(p, code);
    if (!rt->be) return;
    for (Import& im : rt->imports)
        if (im.live) {
            rt->be->release(im.buffer);
            im.live = false;
            im.retained.reset();
        }
}

caliper_producer_status refuse_dead(caliper_producer* rt, caliper_producer_error* error) {
    return fail(error, CALIPER_PRODUCER_DEVICE_LOST, rt->dead,
                "The runtime stopped every program after a lost device; create it again.");
}

#include "compute/producer/producer_declarations.inc"

#if defined(CALIPER_PRODUCER_HAVE_WGSL)
using ModuleOwner = std::unique_ptr<caliper_wgsl_module, void (*)(caliper_wgsl_module*)>;

// 4 and 5: the module, compiled with every buffer index and texel load checked (caliper/wgsl.h,
// BOUNDS CHECKS): Metal has no robust buffer access, and a store past an output would land in
// other memory of the process, such as a training tensor. Then the compute entry point: the one
// named `want`, or the only one.
caliper_producer_status open_module(const std::string& wgsl, const char* want, ModuleOwner* out, std::string* entry,
                                    uint32_t wg[3], caliper_producer_error* error, size_t max_bytes = kSourceBytes,
                                    const char* keep = nullptr) {
    if (caliper_wgsl_abi_version() != CALIPER_WGSL_ABI_VERSION)
        return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kCompilerUnavailable,
                    "The WGSL compiler library has another interface version than this runtime.");
    caliper_wgsl_options opt;
    caliper_wgsl_options_init(&opt);
    opt.max_source_bytes = max_bytes;
    opt.bounds_checks = CALIPER_WGSL_BOUNDS_CHECKED;
    opt.entry_point = keep;   // NULL, or the one entry point that the module keeps
    caliper_wgsl_module* mod = nullptr;
    caliper_wgsl_error we{};
    if (caliper_wgsl_module_create(wgsl.data(), wgsl.size(), &opt, &mod, &we) != CALIPER_WGSL_OK) {
        const std::string msg = we.message ? we.message : "The compiler refused the source.";
        const uint32_t line = we.line, column = we.column;
        caliper_wgsl_error_free(&we);
        return fail(error, CALIPER_PRODUCER_REFUSED, kCompileFailed, msg, line, column);
    }
    out->reset(mod);
    if (want && !*want) return CALIPER_PRODUCER_OK;   // "": the caller picks the entry points itself
    size_t computes = 0;
    for (size_t i = 0, n = caliper_wgsl_module_entry_point_count(mod); i < n; ++i) {
        caliper_wgsl_entry_point ep{};
        if (caliper_wgsl_module_entry_point(mod, i, &ep) != CALIPER_WGSL_OK || ep.stage != CALIPER_WGSL_STAGE_COMPUTE)
            continue;
        ++computes;
        if ((want && !std::strcmp(want, ep.name)) || (!want && computes == 1)) {
            *entry = ep.name;
            std::memcpy(wg, ep.workgroup_size, 3 * sizeof(uint32_t));
        }
    }
    if (entry->empty() || (!want && computes != 1))
        return fail(error, CALIPER_PRODUCER_REFUSED, kNoEntry,
                    want ? std::string("The source has no compute entry point named ") + want + "."
                         : std::string("The source needs exactly one compute entry point, or `entry`."));
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status shader_of(caliper_wgsl_module* mod, const std::string& entry, NativeShader* out,
                                  caliper_producer_error* error);
#endif

// The uniform `shapes`: for each tensor input in order, the last four axes of its import's
// shape, padded with 1 at the front (design/programmable-graphics.md, Generated Header).
void write_shapes(caliper_producer* rt, const Prog& p) {
    if (!p.shapes) return;
    auto* m = static_cast<uint32_t*>(rt->be->mapped(p.shapes));
    if (!m) return;
    size_t slot = 0;
    std::vector<uint32_t> lens;   // the element count of each typed input, in order, after the shapes
    for (const auto& in : p.inputs) {
        const bool unbound = std::find(p.unbound.begin(), p.unbound.end(), in.first) != p.unbound.end();
        if (in.second == 0 && !unbound) continue;   // the place of a buffer input, which the derive half does not bind
        uint32_t v[4] = {1, 1, 1, 1};
        if (unbound) v[0] = v[1] = v[2] = v[3] = 0;   // the declared default of an unbound optional input
        if (const Import* im = import_of(rt, in.second)) {
            const uint32_t n = std::min<uint32_t>(im->ndim, 4);
            for (uint32_t k = 0; k < n; ++k) {
                const int64_t axis = im->shape[im->ndim - n + k];
                v[4 - n + k] = uint32_t(std::clamp<int64_t>(axis, 0, int64_t(UINT32_MAX)));
            }
        }
        std::memcpy(m + slot * 4, v, sizeof v);
        ++slot;
        if (std::find(p.typed.begin(), p.typed.end(), in.first) != p.typed.end()) {
            uint64_t n = 0;   // the elements of the bytes, 0 for an unbound input: the accessor reads zero
            if (const Import* im = import_of(rt, in.second)) {
                const uint32_t bytes = dtype_bytes(im->dtype);
                n = bytes ? im->byte_size / bytes : 0;
            }
            lens.push_back(uint32_t(std::min<uint64_t>(n, UINT32_MAX)));
        }
    }
    if (!lens.empty()) std::memcpy(m + slot * 4, lens.data(), lens.size() * 4);
}

// A rebind of a derive program: the groups of every pass with the new import, made before the
// old ones go, so that a refusal leaves the program as it was.
caliper_producer_status rebind_derive(caliper_producer* rt, Prog* p, uint32_t old_tensor, uint32_t tensor,
                                      caliper_producer_error* error) {
    CALIPER_PRODUCER_POOL {
        auto inputs = p->inputs;
        for (auto& in : inputs)
            if (in.second == old_tensor) in.second = tensor;
        std::swap(p->inputs, inputs);
        std::vector<std::vector<BindGroup>> made;
        for (const DerivePassSlot& d : p->passes) {
            std::vector<BindGroup> groups;
            std::string what;
            if (!make_groups(rt, *p, d.program, &groups, &what, &d.bound)) {
                std::swap(p->inputs, inputs);
                for (auto& g : made)
                    for (BindGroup b : g)
                        if (b) rt->be->release(b);
                const std::string why = rt->be->last_error();
                return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused,
                            "The graphics layer refused the " + what + (why.empty() ? std::string(".") : ": " + why));
            }
            made.push_back(std::move(groups));
        }
        for (size_t i = 0; i < p->passes.size(); ++i) {
            for (BindGroup b : p->passes[i].groups)
                if (b) rt->be->release(b);
            p->passes[i].groups = std::move(made[i]);
        }
        std::vector<uint32_t> tensors;
        for (const auto& in : p->inputs)
            if (in.second && std::find(tensors.begin(), tensors.end(), in.second) == tensors.end())
                tensors.push_back(in.second);
        p->tensors = std::move(tensors);
        write_shapes(rt, *p);
    }
    return CALIPER_PRODUCER_OK;
}

}  // namespace

extern "C" {

uint32_t caliper_producer_abi_version(void) { return CALIPER_PRODUCER_ABI_VERSION; }

void caliper_producer_release(caliper_producer* rt, uint32_t tensor) {
    if (!rt) return;
    Import* im = import_of(rt, tensor);
    if (!im) return;
    for (Prog& p : rt->programs)
        if (p.live && std::find(p.tensors.begin(), p.tensors.end(), tensor) != p.tensors.end())
            stop(p, kImportRefused);
    if (rt->be) rt->be->release(im->buffer);
    im->live = false;
    im->buffer = {};
    im->retained.reset();
}

caliper_producer_status caliper_producer_compile(caliper_producer* rt, const caliper_producer_program_desc* d,
                                                 uint32_t* handle, caliper_producer_error* error) {
    if (!rt || !d || !handle) return fail(error, CALIPER_PRODUCER_ARGUMENT, kCompileFailed, "A pointer is NULL.");
    *handle = 0;
    if (rt->dead) return refuse_dead(rt, error);
    if (rt->blocked)
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, "The runtime awaits confirmed queue completion.");
    // 1. The declaration.
    if (caliper_producer_status s = check_desc(d, error)) return s;
    const std::string wgsl(d->wgsl, d->wgsl_size);
#if defined(CALIPER_PRODUCER_HAVE_SANDBOX)
    const sp::Program blueprint = to_blueprint(d, rt->imports);
    caliper_producer_status refused = CALIPER_PRODUCER_OK;
    if (sandbox_refused(sb::check_declaration(blueprint), error, &refused)) return refused;
    // 3. The source: its size and no directive.
    if (sandbox_refused(sb::check_source(wgsl, kSourceBytes), error, &refused)) return refused;
#endif
    // The fields of struct Params, from the source (sandbox.h); the binder
    // below gives the uniform `params` these bytes.
    std::vector<ParamSlot> param_slots;
#if defined(CALIPER_PRODUCER_HAVE_SANDBOX)
    {
        std::vector<sb::ParamField> fields;
        sb::Verdict why;
        sb::params_fields(wgsl, &fields, &why);
        for (const sb::ParamField& f : fields) {
            ParamSlot slot{f.name, uint32_t(f.type), 0.0};
            for (size_t i = 0; i < d->param_count; ++i)
                if (f.name == d->params[i].name) slot.value = d->params[i].value;
            param_slots.push_back(std::move(slot));
        }
    }
#else
    if (d->param_count)
        return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kParamsMismatch,
                    "This build of the runtime has no sandbox, which reads the struct Params, so params cannot run.");
#endif
#if !defined(CALIPER_PRODUCER_HAVE_WGSL)
    return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kCompilerUnavailable,
                "This build of the runtime has no WGSL compiler, so a program cannot run.");
#else
    CALIPER_PRODUCER_POOL {
        // 4. The compile, with bounds checks, and 5. the entry point.
        ModuleOwner owner(nullptr, &caliper_wgsl_module_destroy);
        std::string entry;
        uint32_t wg[3] = {1, 1, 1};
        if (caliper_producer_status s = open_module(wgsl, d->entry, &owner, &entry, wg, error)) return s;
        caliper_wgsl_module* mod = owner.get();
        if (uint64_t(wg[0]) * wg[1] * wg[2] > kWorkgroupInvocations)
            return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits,
                        "The entry point's workgroup has more than 256 invocations.");

        // 6. The bindings: the sandbox's check, then the runtime's own binder.
        std::vector<Bound> bound;
        for (size_t i = 0, n = caliper_wgsl_module_binding_count(mod); i < n; ++i) {
            caliper_wgsl_binding wb{};
            if (caliper_wgsl_module_binding(mod, i, &wb) != CALIPER_WGSL_OK) continue;
            Bound b;
            b.group = wb.group;
            b.binding = wb.binding;
            b.msl_index = wb.metal_index;
            b.kind = wb.kind == CALIPER_WGSL_BINDING_STORAGE_BUFFER   ? Kind::Storage
                     : wb.kind == CALIPER_WGSL_BINDING_UNIFORM_BUFFER ? Kind::Uniform
                                                                      : Kind::Other;
            b.read = wb.access & CALIPER_WGSL_ACCESS_READ;
            b.write = wb.access & CALIPER_WGSL_ACCESS_WRITE;
            b.size = wb.size;
            b.name = wb.name ? wb.name : "";
            bound.push_back(std::move(b));
        }
#if defined(CALIPER_PRODUCER_HAVE_SANDBOX)
        {
            sb::Reflection refl;
            for (size_t i = 0, n = caliper_wgsl_module_binding_count(mod); i < n; ++i) {
                caliper_wgsl_binding wb{};
                if (caliper_wgsl_module_binding(mod, i, &wb) != CALIPER_WGSL_OK) continue;
                sb::ReflectedBinding rb;
                rb.group = wb.group;
                rb.binding = wb.binding;
                rb.kind = sb::BindingKind(wb.kind);
                rb.read = wb.access & CALIPER_WGSL_ACCESS_READ;
                rb.write = wb.access & CALIPER_WGSL_ACCESS_WRITE;
                rb.size = wb.size;
                rb.name = wb.name ? wb.name : "";
                if (wb.storage_format) rb.storage_format = wb.storage_format;
                refl.bindings.push_back(std::move(rb));
            }
            for (size_t i = 0, n = caliper_wgsl_module_entry_point_count(mod); i < n; ++i) {
                caliper_wgsl_entry_point ep{};
                if (caliper_wgsl_module_entry_point(mod, i, &ep) != CALIPER_WGSL_OK) continue;
                refl.entries.push_back({ep.name, sb::EntryStage(ep.stage),
                                        {ep.workgroup_size[0], ep.workgroup_size[1], ep.workgroup_size[2]},
                                        ep.workgroup_memory, {}, {}});
            }
            if (sandbox_refused(sb::check_program(blueprint, refl), error, &refused)) return refused;
        }
#endif
        const bool geometry = d->output_kind == CALIPER_PRODUCER_GEOMETRY;
        const bool tensor = d->output_kind == CALIPER_PRODUCER_TENSOR;
        uint64_t elements = 0;
        if (tensor) {
            elements = 1;
            for (uint32_t i = 0; i < d->tensor_ndim; ++i) elements *= uint64_t(d->tensor_shape[i]);
        }
        auto input_of = [&](const std::string& n) -> const caliper_producer_input* {
            for (size_t i = 0; i < d->input_count; ++i)
                if (n == d->inputs[i].var) return &d->inputs[i];
            return nullptr;
        };
        auto declared_array = [&](const std::string& n) {
            for (size_t i = 0; i < d->array_count; ++i)
                if (n == d->arrays[i]) return true;
            return false;
        };
        bool has_count = false, has_pixels = false, has_out = false, frame = false;
        std::vector<std::string> arrays_bound;
        std::vector<uint32_t> tensors;
        for (const Bound& b : bound) {
            const std::string where = " (" + b.name + ", group " + std::to_string(b.group) + " binding " +
                                      std::to_string(b.binding) + ")";
            if (const caliper_producer_input* in = input_of(b.name)) {
                // The read-only rule: an input is var<storage, read>, never anything that writes.
                if (b.kind != Kind::Storage || b.write)
                    return fail(error, CALIPER_PRODUCER_REFUSED, kWritesInput,
                                "The input " + b.name + " must be declared var<storage, read>, because a program "
                                "never writes a tensor of the script" + where + ".");
                if (!import_of(rt, in->tensor))
                    return fail(error, CALIPER_PRODUCER_REFUSED, kUnknownInput,
                                "The input " + b.name + " has no imported tensor.");
                if (std::find(tensors.begin(), tensors.end(), in->tensor) == tensors.end())
                    tensors.push_back(in->tensor);
                continue;
            }
            const bool output = geometry ? (declared_array(b.name) || b.name == "count")
                                : tensor ? b.name == "out"
                                         : b.name == "pixels";
            if (output) {
                if (b.kind != Kind::Storage || !b.write)
                    return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch,
                                "The output " + b.name + " must be declared var<storage, read_write>" + where + ".");
                if (b.name == "count") has_count = true;
                else if (b.name == "pixels") has_pixels = true;
                else if (b.name == "out") has_out = true;
                else arrays_bound.push_back(b.name);
                continue;
            }
            if (b.name == "caliper") {
                if (b.kind != Kind::Uniform || b.size > kFrameBytes)
                    return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch,
                                "The binding caliper must be var<uniform> of the 32-byte struct CaliperFrame" + where + ".");
                frame = true;
                continue;
            }
            if (b.name == "params" && !param_slots.empty()) {
                if (b.kind != Kind::Uniform || b.size > param_slots.size() * 4 + 15)
                    return fail(error, CALIPER_PRODUCER_REFUSED, kParamsMismatch,
                                "The binding params must be var<uniform> params: Params" + where + ".");
                continue;
            }
            return fail(error, CALIPER_PRODUCER_REFUSED, kBindingUndeclared,
                        "The binding " + b.name + " is not an input, an output, params or caliper" + where + ".");
        }
        if (geometry) {
            if (!has_count)
                return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch,
                            "A geometry program must write var<storage, read_write> count: atomic<u32>.");
            for (size_t i = 0; i < d->array_count; ++i)
                if (std::find(arrays_bound.begin(), arrays_bound.end(), d->arrays[i]) == arrays_bound.end())
                    return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch,
                                std::string("The declared array ") + d->arrays[i] + " is not written by the entry point.");
        } else if (tensor) {
            if (!has_out)
                return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch,
                            "A tensor program must write var<storage, read_write> out: array<f32>.");
        } else if (!has_pixels) {
            return fail(error, CALIPER_PRODUCER_REFUSED, kOutputMismatch,
                        "A pixels program must write var<storage, read_write> pixels: array<u32>.");
        }

        // 8. The memory: the output buffers and the bound tensors.
        uint64_t memory = geometry ? 4 : tensor ? elements * 4 : uint64_t(d->width) * d->height * 4;
        if (geometry)
            for (size_t i = 0; i < d->array_count; ++i)
                memory += uint64_t(d->max_count) * (std::strcmp(d->arrays[i], "positions") ? 4 : 12);
        for (uint32_t h : tensors) memory += import_of(rt, h)->byte_size;
        if (memory > d->memory_limit_bytes)
            return fail(error, CALIPER_PRODUCER_OVER_BUDGET, kOverMemory,
                        "The outputs and the bound tensors take " + std::to_string(memory) +
                            " bytes, above limits.memory_mb of " + std::to_string(d->memory_limit_bytes) + " bytes.");

        // The dispatch: the declared counts, else derived from the output.
        uint32_t dispatch[3] = {d->workgroups[0], d->workgroups[1], d->workgroups[2]};
        if (!dispatch[0] && !dispatch[1] && !dispatch[2]) {
            if (geometry) {
                dispatch[0] = (d->max_count + wg[0] - 1) / wg[0];
                dispatch[1] = dispatch[2] = 1;
            } else if (tensor) {
                dispatch[0] = uint32_t(std::min<uint64_t>((elements + wg[0] - 1) / wg[0], UINT32_MAX));
                dispatch[1] = dispatch[2] = 1;
            } else {
                dispatch[0] = (d->width + wg[0] - 1) / wg[0];
                dispatch[1] = (d->height + wg[1] - 1) / wg[1];
                dispatch[2] = 1;
            }
        }
        for (uint32_t& x : dispatch) x = std::max(1u, x);
        if (dispatch[0] > kWorkgroupsPerDimension || dispatch[1] > kWorkgroupsPerDimension ||
            dispatch[2] > kWorkgroupsPerDimension)
            return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits,
                        "The derived workgroup count is above 65535; give `workgroups` or a larger workgroup size.");

        if (!ensure_device(rt))
            return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, no_device_message());
        Backend& be = *rt->be;

        // The MSL of the entry point. A caliper_producer_prepare() of the same source compiled it
        // already, and the layer then takes that library and pipeline.
        NativeShader native_shader;
        if (caliper_producer_status s = shader_of(mod, entry, &native_shader, error)) return s;

        // 9. The layer: the program, the pipeline, the outputs and the bind groups.
        Prog p;
        p.live = true;
        p.id = d->id;
        p.kind = d->output_kind;
        p.max_count = geometry ? d->max_count : 0;
        p.width = geometry || tensor ? 0 : d->width;
        p.height = geometry || tensor ? 0 : d->height;
        p.tensor_elements = elements;
        p.params = param_slots;
        p.frame = frame;
        std::memcpy(p.dispatch, dispatch, sizeof dispatch);
        p.tensors = tensors;
        p.time_limit_ms = d->time_limit_ms;
        p.memory_bytes = memory;
        auto layer_fail = [&](const std::string& what) {
            const std::string why = be.last_error();
            free_prog(rt, p);
            return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused,
                        "The graphics layer refused the " + what + (why.empty() ? std::string(".") : ": " + why));
        };

        std::vector<BindingDesc> descs;
        for (const Bound& b : bound) {
            BindingDesc bd{};
            bd.group = uint8_t(b.group);
            bd.binding = uint8_t(b.binding);
            bd.type = b.kind == Kind::Uniform ? BindingType::Uniform
                      : b.write               ? BindingType::StorageReadWrite
                                              : BindingType::Storage;
            bd.stages = kStageCompute;
            bd.dynamic = b.name == "caliper";
            bd.size = uint32_t(b.name == "caliper" ? kFrameBytes : std::min<uint64_t>(b.size, UINT32_MAX));
            bd.msl_index = uint8_t(b.msl_index);
            descs.push_back(bd);
        }
        EntryDesc ed;
        ed.name = entry.c_str();
        ed.stage = kStageCompute;
        for (int i = 0; i < 3; ++i) ed.workgroup_size[i] = uint16_t(wg[i]);
        ProgramDesc pd;
        const std::string label = "program " + p.id;
        pd.label = label.c_str();
        pd.entries = &ed;
        pd.entry_count = 1;
        pd.bindings = descs.data();
        pd.binding_count = uint8_t(descs.size());
        native_shader.apply(pd);
        p.program = be.create_program(pd);
        if (!p.program) return layer_fail("program");
        ComputePipelineDesc cd{p.program, entry.c_str(), label.c_str()};
        p.pipeline = be.create_compute_pipeline(cd);
        if (!p.pipeline) return layer_fail("pipeline");

        auto make_output = [&](uint64_t bytes, const char* name) -> Buffer {
            BufferDesc bd;
            bd.size = std::max<uint64_t>(16, align4(bytes));
            bd.usage = kStorage | kCopySrc;
            bd.host_visible = true;
            bd.label = name;
            return output_buffer(rt, bd);
        };
        if (geometry) {
            p.count = make_output(4, "count");
            if (!p.count) return layer_fail("counter");
            for (size_t i = 0; i < d->array_count; ++i) {
                OutputArray a;
                a.name = d->arrays[i];
                a.words = a.name == "positions" ? 3 : 1;
                a.bytes = uint64_t(d->max_count) * a.words * 4;
                a.buffer = make_output(a.bytes, d->arrays[i]);
                if (!a.buffer) return layer_fail("output " + a.name);
                p.arrays.push_back(std::move(a));
            }
        } else if (tensor) {
            OutputArray a;
            a.name = "out";
            a.bytes = elements * 4;
            a.buffer = make_output(a.bytes, "out");
            if (!a.buffer) return layer_fail("output out");
            p.arrays.push_back(std::move(a));
        } else {
            OutputArray a;
            a.name = "pixels";
            a.bytes = uint64_t(d->width) * d->height * 4;
            a.buffer = make_output(a.bytes, "pixels");
            if (!a.buffer) return layer_fail("output pixels");
            p.arrays.push_back(std::move(a));
        }

        if (!p.params.empty()) {
            BufferDesc bd;
            bd.size = params_bytes(p);
            bd.usage = kUniform;
            bd.host_visible = true;
            bd.label = "params";
            p.params_buffer = be.create_buffer(bd);
            if (!p.params_buffer) return layer_fail("params buffer");
            write_params(be, p);
        }

        p.bound = bound;
        for (size_t i = 0; i < d->input_count; ++i) p.inputs.emplace_back(d->inputs[i].var, d->inputs[i].tensor);
        std::string what;
        if (!make_groups(rt, p, p.program, &p.groups, &what)) return layer_fail(what);
        rt->programs.push_back(std::move(p));
        *handle = uint32_t(rt->programs.size());
    }
    return CALIPER_PRODUCER_OK;
#endif
}

caliper_producer_status caliper_producer_rebind(caliper_producer* rt, uint32_t program, uint32_t old_tensor,
                                                uint32_t tensor, caliper_producer_error* error) {
    if (!rt) return fail(error, CALIPER_PRODUCER_ARGUMENT, kImportRefused, "A pointer is NULL.");
    if (rt->dead) return refuse_dead(rt, error);
    if (rt->blocked)
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, "The runtime awaits confirmed queue completion.");
    Prog* p = prog_of(rt, program);
    const Import* before = import_of(rt, old_tensor);
    const Import* after = import_of(rt, tensor);
    if (!p || !after)
        return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnknownInput, "The program or the new import is unknown.");
    if (std::find(p->tensors.begin(), p->tensors.end(), old_tensor) == p->tensors.end())
        return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnknownInput, "The program does not bind the old import.");
    if (before && before->byte_size != after->byte_size)
        return fail(error, CALIPER_PRODUCER_REFUSED, kImportRefused,
                    "The new import of " + after->name + " has another size; the program must compile again.");
    // The header of a typed input is specialised to the bound dtype, and every module reads its type.
    if (before && before->dtype != after->dtype)
        return fail(error, CALIPER_PRODUCER_REFUSED, kImportRefused,
                    "The new import of " + after->name + " has another dtype; the program must compile again.");
    if (p->derive) return rebind_derive(rt, p, old_tensor, tensor, error);
    CALIPER_PRODUCER_POOL {
        Prog next;   // the bindings with the new import, made before the old groups go
        next.id = p->id;
        next.program = p->program;
        next.count = p->count;
        next.params = p->params;
        next.params_buffer = p->params_buffer;
        next.bound = p->bound;
        next.inputs = p->inputs;
        for (auto& in : next.inputs)
            if (in.second == old_tensor) in.second = tensor;
        next.arrays = p->arrays;
        std::vector<BindGroup> groups;
        std::string what;
        if (!make_groups(rt, next, next.program, &groups, &what)) {
            const std::string why = rt->be->last_error();
            return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused,
                        "The graphics layer refused the " + what + (why.empty() ? std::string(".") : ": " + why));
        }
        for (BindGroup g : p->groups)
            if (g) rt->be->release(g);
        p->groups = std::move(groups);
        p->inputs = std::move(next.inputs);
        std::vector<uint32_t> tensors;
        for (const auto& in : p->inputs)
            if (std::find(tensors.begin(), tensors.end(), in.second) == tensors.end()) tensors.push_back(in.second);
        p->tensors = std::move(tensors);
    }
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status caliper_producer_run(caliper_producer* rt, const uint32_t* programs, size_t count,
                                             const caliper_producer_frame* frame, caliper_producer_pass* pass,
                                             caliper_producer_error* error) {
    if (pass) *pass = caliper_producer_pass{0, -1.0, 0, 0, 0};
    if (!rt || (count && !programs) || !frame)
        return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnavailable, "A pointer is NULL.");
    if (rt->dead) return refuse_dead(rt, error);
    if (rt->blocked)
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, "The runtime awaits confirmed queue completion.");
    if (!rt->be || count == 0) return CALIPER_PRODUCER_OK;
    Backend& be = *rt->be;
    const double start = now_ms();
    double gpu_sum = -1.0;
    (void)be.take_stats();   // the GPU times below are this pass's only
    for (size_t i = 0; i < count; ++i) {
        Prog* p = prog_of(rt, programs[i]);
        if (!p || p->state == CALIPER_PRODUCER_STOPPED) continue;
        CALIPER_PRODUCER_POOL {
            PassInputs inputs;
            if (auto status = prepare_inputs(rt, p, inputs, error)) return status;
            if (p->count) {
                if (auto* c = static_cast<uint32_t*>(be.mapped(p->count))) *c = 0;
            }
            // A derive program: its counters return to zero, and a resource with `clear` is
            // zeroed, before the run. The last run completed, because a pass waits before it
            // returns.
            for (ResourceSlot& r : p->resources) {
                if (r.counter) {
                    if (auto* c = static_cast<uint32_t*>(be.mapped(r.counter))) *c = 0;
                }
                if (r.size) {   // a texture's size starts at its largest sides; the derive half may set less
                    if (auto* z = static_cast<uint32_t*>(be.mapped(r.size))) {
                        z[0] = r.width;
                        z[1] = r.height;
                    }
                }
                if (r.clear) {
                    if (void* m = be.mapped(r.buffer)) std::memset(m, 0, size_t(r.bytes));
                }
            }
            Frame f;
            uint32_t offsets[1] = {0};
            uint32_t offset_count = 0;
            if (p->frame) {
                CaliperFrame cf{};
                cf.step = uint32_t(frame->step < 0 ? 0 : frame->step);
                cf.pass_index = uint32_t(p->runs);
                cf.max_count = p->max_count;
                cf.width = p->width;
                cf.height = p->height;
                cf.time_s = float(frame->time_s);
                cf.every = frame->every;
                offsets[0] = f.uniform(&cf, sizeof cf);
                offset_count = 1;
            }
            if (p->derive) {
                // Every pass in its order, in one submit. Metal orders two compute encoders of
                // one command buffer that share a buffer of the runtime, which tracks hazards:
                // that is the barrier between two passes.
                for (const DerivePassSlot& d : p->passes)
                    f.dispatch(d.pipeline, View<BindGroup>(d.groups.data(), d.groups.size()),
                               View<uint32_t>(offsets, d.frame ? offset_count : 0), d.dispatch[0], d.dispatch[1],
                               d.dispatch[2]);
            } else {
                f.dispatch(p->pipeline, View<BindGroup>(p->groups.data(), p->groups.size()),
                           View<uint32_t>(offsets, offset_count), p->dispatch[0], p->dispatch[1], p->dispatch[2]);
            }
            std::string transfer_error;
            auto failed_transfer = [&]() {
                rt->blocked = true;
                p->output_failed = true;
                for (Prog& pending : rt->programs) if (pending.live) stop(pending, kLayerRefused);
                if (pass) { ++pass->failed; pass->wall_ms = now_ms() - start; }
                return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused,
                            "The device pool could not transfer buffer ownership: " + transfer_error);
            };
            if (!inputs.acquire(transfer_error)) return failed_transfer();
            const Serial s = be.submit(std::move(f));
            if (s == 0) {
                p->output_failed = true;
                if (lost_at_submit(be)) {
                    p->last_failure = "The GPU device was lost when a pass was submitted.";
                    ++p->failed_passes;
                    stop_all(rt, kDeviceLost);
                    if (pass) { ++pass->failed; pass->wall_ms = now_ms() - start; }
                    return fail(error, CALIPER_PRODUCER_DEVICE_LOST, kDeviceLost, p->last_failure);
                }
                if (!inputs.release(transfer_error)) return failed_transfer();
                stop(*p, kLayerRefused);
                if (pass) pass->stopped++;
                continue;
            }
            // Caliper's work complete: the wait until the GPU ends the pass, with no clock of
            // Caliper's own. A pass on the GPU cannot be stopped; a pass that the driver ends is a
            // failed pass or a lost device below. A long pass thus holds the training step, as
            // PyTorch's own work on a hung GPU does.
            const bool waited = be.wait(s);
            // A command-buffer error counts as a failed pass. The caller can keep the last
            // published version and retry at the next pass.
            std::string why;
            bool device_lost = false;
            const bool failed = be.submit_failure(s, &why, &device_lost);
            // A fence poll can retire a failed serial. Never submit a release on a lost device.
            if (waited && !device_lost && !inputs.release(transfer_error)) return failed_transfer();
            if (failed) {
                (void)be.take_stats();
                p->last_pass_ms = -1.0;
                p->output_failed = true;
                ++p->failed_passes;
                if (device_lost) {
                    // The process lost the device: every later command buffer fails too. Every
                    // program stops; a new runtime can run them again.
                    p->last_failure = "The GPU device was lost during a pass of " + p->id + ": " + why +
                                      ". Every program of this runtime stopped; a new runtime can run them again.";
                    stop_all(rt, kDeviceLost);
                    if (pass) {
                        pass->wall_ms = now_ms() - start;
                        ++pass->failed;
                    }
                    return fail(error, CALIPER_PRODUCER_DEVICE_LOST, kDeviceLost, p->last_failure);
                }
                p->last_failure = "The GPU ended a pass of " + p->id + " with an error: " + why +
                                  ". The program runs again at its next pass.";
                if (pass) pass->failed++;
                continue;
            }
            if (!waited) {
                p->last_failure = "The graphics queue did not confirm completion. The runtime stopped and retains its inputs.";
                p->output_failed = true;
                ++p->failed_passes;
                rt->blocked = true;
                for (Prog& pending : rt->programs) if (pending.live) stop(pending, kLayerRefused);
                if (pass) { ++pass->failed; pass->wall_ms = now_ms() - start; }
                return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, p->last_failure);
            }
            const Stats st = be.take_stats();
            p->last_pass_ms = st.gpu_submits > 0 ? st.gpu_ms : -1.0;
            if (p->last_pass_ms >= 0) gpu_sum = (gpu_sum < 0 ? 0 : gpu_sum) + p->last_pass_ms;
            p->output_failed = false;
            p->runs++;
            p->last_step = frame->step;
            p->state = CALIPER_PRODUCER_RUNNING;
            if (p->derive) {
                for (ResourceSlot& r : p->resources) {
                    const auto* c = r.counter ? static_cast<const uint32_t*>(be.mapped(r.counter)) : nullptr;
                    r.valid = r.counted ? (c ? std::min(*c, r.count) : 0) : r.count;
                    if (r.size) {
                        // The version's size from the derive half, checked against the largest sides and
                        // the texels before its product, which is then below 2^26: a size outside them
                        // gives a version without texels.
                        const auto* z = static_cast<const uint32_t*>(be.mapped(r.size));
                        const uint32_t w = z ? z[0] : 0, h = z ? z[1] : 0;
                        const bool ok = w >= 1 && w <= r.width && h >= 1 && h <= r.height &&
                                        uint64_t(w) * h <= r.count;
                        r.version_width = ok ? w : 0;
                        r.version_height = ok ? h : 0;
                        r.valid = ok ? w * h : 0;
                    }
                }
            } else if (p->count) {
                const auto* c = static_cast<const uint32_t*>(be.mapped(p->count));
                p->valid = c ? std::min(*c, p->max_count) : 0;
            } else if (p->kind == CALIPER_PRODUCER_TENSOR) {
                p->valid = uint32_t(p->tensor_elements);
            } else {
                p->valid = p->width * p->height;
            }
            if (pass) pass->ran++;
            // A pass over the program's time_ms does not stop it: the library runs the program at a
            // lower rate (sdk/python/caliper/_programs_step.py), as a browser gives a page whose frame
            // work runs long fewer frames.
        }
    }
    if (pass) {
        pass->wall_ms = now_ms() - start;
        pass->gpu_ms = gpu_sum;
    }
    return CALIPER_PRODUCER_OK;
}

static caliper_producer_status read_output_info(caliper_producer* rt, uint32_t program, const char* name,
                                                     caliper_producer_output* out, caliper_producer_error* error) {
    if (!rt || !name || !out) return fail(error, CALIPER_PRODUCER_ARGUMENT, kOutputMismatch, "A pointer is NULL.");
    *out = caliper_producer_output{};
    Prog* p = prog_of(rt, program);
    if (!p) return fail(error, CALIPER_PRODUCER_ARGUMENT, kOutputMismatch, "The program handle is unknown.");
    if (rt->dead) return refuse_dead(rt, error);
    if (p->output_failed) return fail(error, CALIPER_PRODUCER_REFUSED, caliper_codes::kProgramPassFailed, p->last_failure);
    for (const OutputArray& a : p->arrays) {
        if (a.name != name) continue;
        out->buffer = native_buffer(*rt->be, a.buffer);
        out->byte_offset = 0;
        out->count = p->runs ? p->valid : 0;
        out->words = a.words;
        out->byte_size = uint64_t(out->count) * a.words * 4;
        return CALIPER_PRODUCER_OK;
    }
    return fail(error, CALIPER_PRODUCER_ARGUMENT, kOutputMismatch,
                std::string("The program ") + p->id + " has no output " + name + ".");
}

caliper_producer_status caliper_producer_set_params(caliper_producer* rt, uint32_t program,
                                                    const caliper_producer_param* params, size_t count,
                                                    caliper_producer_error* error) {
    if (!rt || (count && !params)) return fail(error, CALIPER_PRODUCER_ARGUMENT, kParamsMismatch, "A pointer is NULL.");
    if (rt->dead) return refuse_dead(rt, error);
    if (rt->blocked)
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, "The runtime awaits confirmed queue completion.");
    Prog* p = prog_of(rt, program);
    if (!p) return fail(error, CALIPER_PRODUCER_ARGUMENT, kParamsMismatch, "The program handle is unknown.");
    // Every name first, so that a refusal changes nothing.
    for (size_t i = 0; i < count; ++i) {
        const char* n = params[i].name;
        const bool known = n && std::any_of(p->params.begin(), p->params.end(),
                                            [&](const ParamSlot& s) { return s.name == n; });
        if (!known)
            return fail(error, CALIPER_PRODUCER_REFUSED, kParamsMismatch,
                        std::string("The program ") + p->id + " has no param " + (n ? n : "(null)") + ".");
        if (!std::isfinite(params[i].value))
            return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits, std::string("The param ") + n + " is not finite.");
    }
    for (size_t i = 0; i < count; ++i)
        for (ParamSlot& s : p->params)
            if (s.name == params[i].name) s.value = params[i].value;
    if (rt->be && p->params_buffer) write_params(*rt->be, *p);
    return CALIPER_PRODUCER_OK;
}

caliper_producer_status caliper_producer_read_status(caliper_producer* rt, uint32_t program,
                                                     caliper_producer_program_status* out) {
    if (!rt || !out) return CALIPER_PRODUCER_ARGUMENT;
    Prog* p = prog_of(rt, program);
    if (!p) return CALIPER_PRODUCER_ARGUMENT;
    out->state = p->state;
    out->runs = p->runs;
    out->last_step = p->last_step;
    out->last_pass_ms = p->last_pass_ms;
    out->memory_bytes = p->memory_bytes;
    out->stop_code = p->stop_code;
    out->failed_passes = p->failed_passes;
    out->last_failure = p->last_failure.empty() ? nullptr : p->last_failure.c_str();
    return CALIPER_PRODUCER_OK;
}

void caliper_producer_remove(caliper_producer* rt, uint32_t program) {
    if (!rt) return;
    Prog* p = prog_of(rt, program);
    if (!p) return;
    free_prog(rt, *p);
    p->live = false;
}

void caliper_producer_destroy(caliper_producer* rt) {
    if (!rt) return;
    CALIPER_PRODUCER_POOL {
        if (rt->be) {
            for (Prog& p : rt->programs)
                if (p.live) free_prog(rt, p);
            for (Import& im : rt->imports)
                if (im.live) rt->be->release(im.buffer);
            // Retire the backend without a wait. The reaper retains any pending GPU resources.
            retire_backend(std::move(rt->be));
        }
        delete rt;
    }
}

caliper_producer_status caliper_producer_compile_derive(caliper_producer* rt, const caliper_producer_derive_desc* d,
                                                        uint32_t* handle, caliper_producer_error* error) {
    if (handle) *handle = 0;
    if (!rt || !d || !handle) return fail(error, CALIPER_PRODUCER_ARGUMENT, kCompileFailed, "A pointer is NULL.");
    if (rt->dead) return refuse_dead(rt, error);
    if (rt->blocked)
        return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused, "The runtime awaits confirmed queue completion.");
    // 1. The declaration: counts, sizes and limits, before anything is composed or allocated.
    if (caliper_producer_status s = check_derive_desc(d, error)) return s;
#if !defined(CALIPER_PRODUCER_HAVE_SANDBOX) || !defined(CALIPER_PRODUCER_HAVE_WGSL)
    return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kCompilerUnavailable,
                "This build of the runtime has no composer of pieces or no WGSL compiler, so a derive half cannot run.");
#else
    // The imports of the tensor inputs, with the dtype that the piece declares: one of its types.
    std::map<std::string, std::string> bound_types;
    for (size_t i = 0; i < d->input_count; ++i) {
        if (!d->inputs[i].tensor) continue;
        const Import* im = import_of(rt, d->inputs[i].tensor);
        if (!im)
            return fail(error, CALIPER_PRODUCER_REFUSED, kUnknownInput,
                        std::string("The input ") + d->inputs[i].var + " has no imported tensor.");
        const char* want = d->input_types ? d->input_types[i] : "f32";
        const char* have = dtype_name(im->dtype);
        const std::vector<std::string> types = sp::tensor_dtypes(want);
        if (!have || std::find(types.begin(), types.end(), have) == types.end())
            return fail(error, CALIPER_PRODUCER_REFUSED, kBadBinding,
                        std::string("The input ") + d->inputs[i].var + " wants " + want + ", but the tensor " +
                            im->name + " holds " + (have ? have : "another type") + ".");
        bound_types[d->inputs[i].var] = have;   // the header that the composer specialises to it
    }
    // 2. The module: the generated header, the lib modules, common.wgsl and derive.wgsl, composed
    // here from the declaration as the app composes it.
    const sp::Piece piece = piece_of(d);
    // The section common holds the lib modules before common.wgsl; split, so that the composer
    // blanks the modules that read the draw prelude, as in the app.
    sb::Resolved resolved = d->common_size ? sb::split_common(std::string_view(d->common, d->common_size)) : sb::Resolved{};
    resolved.files["derive.wgsl"] = std::string(d->wgsl, d->wgsl_size);
    const sb::Composed composed = sb::compose_derive(piece, resolved, bound_types);
    if (!composed.verdict.ok())
        return fail(error, CALIPER_PRODUCER_REFUSED, static_code(composed.verdict.code), composed.verdict.message);
    if (composed.text.size() > kComposedBytes)
        return fail(error, CALIPER_PRODUCER_REFUSED, kTooLarge, "The composed module is above 1 MiB.");
    // A compiler message names the file and its line, with the column unchanged.
    auto in_file = [&](caliper_producer_status s) {
        if (error && error->line) {
            for (const sb::Segment& seg : composed.segments)
                if (error->line >= seg.first_line && error->line < seg.first_line + seg.lines) {
                    error->line = error->line - seg.first_line + 1;
                    const std::string m = seg.part + ", line " + std::to_string(error->line) + ": " +
                                          (error->message ? error->message : "");
                    std::free(error->message);
                    error->message = dup_text(m);
                    break;
                }
        }
        return s;
    };
    CALIPER_PRODUCER_POOL {
        // 3. The compile of each pass, with every buffer index checked (Bounds Checks of
        // design/gpu-programs.md): the module that keeps only the pass's entry point, thus the pass
        // binds only what that entry point uses, with Metal indices and a sizes buffer of its own.
        std::vector<ModuleOwner> owners;
        owners.reserve(d->pass_count);
        std::vector<std::array<uint32_t, 3>> sizes(d->pass_count);

        // 5. The bindings that the header declares: each one of a pass's reflection is one of them
        // at its place. A piece declares no binding, thus anything else is refused, and a tensor
        // input is read only (the read-only rule; the layer's read_only flag refuses it again).
        struct Expected {
            std::string name;
            uint32_t group, binding;
            Kind kind;
            bool write;
            int resource;   // index into the resources, or -1
        };
        std::vector<Expected> expected{{"caliper", 0, 0, Kind::Uniform, false, -1}};
        if (d->param_count) expected.push_back({"params", 0, 1, Kind::Uniform, false, -1});
        size_t tensor_inputs = 0;
        for (size_t i = 0; i < d->input_count; ++i)
            if (d->inputs[i].tensor || (d->input_unbound && d->input_unbound[i])) {
                expected.push_back({d->inputs[i].var, 1, uint32_t(i), Kind::Storage, false, -1});
                ++tensor_inputs;
            }
        if (tensor_inputs) expected.push_back({"shapes", 0, 2, Kind::Uniform, false, -1});
        for (size_t i = 0; i < d->resource_count; ++i) {
            expected.push_back({d->resources[i].id, 2, uint32_t(2 * i), Kind::Storage, true, int(i)});
            if (d->resources[i].counted)
                expected.push_back({std::string(d->resources[i].id) + "_count", 2, uint32_t(2 * i + 1), Kind::Storage,
                                    true, -1});
            if (d->resources[i].kind == CALIPER_PRODUCER_RESOURCE_TEXTURE)
                expected.push_back({std::string(d->resources[i].id) + "_size", 2, uint32_t(2 * i + 1), Kind::Storage,
                                    true, -1});
        }
        std::vector<std::vector<Bound>> pass_bound(d->pass_count);
        bool frame = false;
        for (size_t i = 0; i < d->pass_count; ++i) {
            const std::string where = "derive.passes[" + std::to_string(i) + "]";
            owners.emplace_back(nullptr, &caliper_wgsl_module_destroy);
            std::string none;
            uint32_t wg0[3] = {1, 1, 1};
            if (caliper_producer_status s = open_module(composed.text, "", &owners.back(), &none, wg0, error,
                                                        kComposedBytes, d->passes[i].entry)) {
                if (error && error->code == kCompileFailed && error->line == 0 && error->message &&
                    std::strstr(error->message, "no entry point named")) {
                    std::free(error->message);
                    error->message = nullptr;
                    return fail(error, CALIPER_PRODUCER_REFUSED, kEntryStage,
                                std::string("derive.wgsl has no compute entry point ") + d->passes[i].entry + ".");
                }
                return in_file(s);
            }
            caliper_wgsl_module* mod = owners.back().get();

            // 4. The entry point of the pass: a compute entry with at most 256 invocations and no
            // workgroup memory, which a Metal dispatch here does not give.
            caliper_wgsl_entry_point ep{};
            if (caliper_wgsl_module_entry_point_count(mod) != 1 ||
                caliper_wgsl_module_entry_point(mod, 0, &ep) != CALIPER_WGSL_OK || std::strcmp(ep.name, d->passes[i].entry))
                return fail(error, CALIPER_PRODUCER_REFUSED, kEntryStage,
                            std::string("derive.wgsl has no compute entry point ") + d->passes[i].entry + ".");
            if (ep.stage != CALIPER_WGSL_STAGE_COMPUTE)
                return fail(error, CALIPER_PRODUCER_REFUSED, kEntryStage,
                            std::string("The entry point ") + ep.name + " of " + where + " is not a compute entry point.");
            sizes[i] = {ep.workgroup_size[0], ep.workgroup_size[1], ep.workgroup_size[2]};
            if (uint64_t(sizes[i][0]) * sizes[i][1] * sizes[i][2] > kWorkgroupInvocations)
                return fail(error, CALIPER_PRODUCER_REFUSED, kOverLimits,
                            std::string("The workgroup of ") + d->passes[i].entry + " has more than 256 invocations.");
            if (ep.workgroup_memory > 0)
                return fail(error, CALIPER_PRODUCER_REFUSED, kWorkgroupMemory,
                            std::string("The entry point ") + ep.name + " of " + where + " uses " +
                                std::to_string(ep.workgroup_memory) + " bytes of var<workgroup>, which a pass of a "
                                "piece cannot have.");

            uint32_t storage = 0;
            for (size_t k = 0, n = caliper_wgsl_module_binding_count(mod); k < n; ++k) {
                caliper_wgsl_binding wb{};
                if (caliper_wgsl_module_binding(mod, k, &wb) != CALIPER_WGSL_OK) continue;
                Bound b;
                b.group = wb.group;
                b.binding = wb.binding;
                b.msl_index = wb.metal_index;
                b.kind = wb.kind == CALIPER_WGSL_BINDING_STORAGE_BUFFER   ? Kind::Storage
                         : wb.kind == CALIPER_WGSL_BINDING_UNIFORM_BUFFER ? Kind::Uniform
                                                                          : Kind::Other;
                b.read = wb.access & CALIPER_WGSL_ACCESS_READ;
                b.write = wb.access & CALIPER_WGSL_ACCESS_WRITE;
                b.size = wb.size;
                b.name = wb.name ? wb.name : "";
                const std::string at = " (" + b.name + ", group " + std::to_string(b.group) + " binding " +
                                       std::to_string(b.binding) + ")";
                const auto e = std::find_if(expected.begin(), expected.end(), [&](const Expected& x) {
                    return x.name == b.name && x.group == b.group && x.binding == b.binding;
                });
                if (e == expected.end())
                    return fail(error, CALIPER_PRODUCER_REFUSED, kBindingNotAllowed,
                                "The binding" + at + " is not one of the generated header; a piece declares no binding.");
                if (e->group == 1 && (b.kind != Kind::Storage || b.write))
                    return fail(error, CALIPER_PRODUCER_REFUSED, kWritesInput,
                                "The input " + b.name + " must be var<storage, read>, because a program never writes a "
                                "tensor of the script" + at + ".");
                if (b.kind != e->kind || b.write != e->write)
                    return fail(error, CALIPER_PRODUCER_REFUSED, kBindingNotAllowed,
                                "The binding" + at + " differs from the generated header.");
                if (e->resource >= 0) {
                    uint32_t stride = 0;
                    std::string why;
                    element_stride(d->resources[e->resource], &stride, &why);
                    if (b.size != stride)
                        return fail(error, CALIPER_PRODUCER_REFUSED, kBadLayout,
                                    "The compiler lays out one element of " + b.name + " in " + std::to_string(b.size) +
                                        " bytes, and the manifest in " + std::to_string(stride) + ".");
                }
                if (b.kind == Kind::Storage) ++storage;
                frame = frame || b.name == "caliper";
                pass_bound[i].push_back(std::move(b));
            }
            if (storage > kPassStorageMax)
                return fail(error, CALIPER_PRODUCER_REFUSED, kOverWebLimits,
                            "The entry point " + std::string(d->passes[i].entry) + " of " + where + " binds " +
                                std::to_string(storage) + " storage buffers; one derive pass binds at most 8.");
        }

        // 6. The memory: the resources, the counters and the bound tensors, each bounded before.
        std::vector<uint32_t> tensors;
        for (size_t i = 0; i < d->input_count; ++i)
            if (d->inputs[i].tensor &&
                std::find(tensors.begin(), tensors.end(), d->inputs[i].tensor) == tensors.end())
                tensors.push_back(d->inputs[i].tensor);
        uint64_t memory = 0;
        std::vector<uint32_t> strides(d->resource_count);
        for (size_t i = 0; i < d->resource_count; ++i) {
            std::string why;
            element_stride(d->resources[i], &strides[i], &why);
            memory += resource_bytes(d->resources[i], strides[i]) + (d->resources[i].counted ? 4 : 0) +
                      (d->resources[i].kind == CALIPER_PRODUCER_RESOURCE_TEXTURE ? 8 : 0);
        }
        for (uint32_t h : tensors) memory += import_of(rt, h)->byte_size;
        if (memory > d->memory_limit_bytes)
            return fail(error, CALIPER_PRODUCER_OVER_BUDGET, kOverMemory,
                        "The resources and the bound tensors take " + std::to_string(memory) +
                            " bytes, above derive.memory_mb of " + std::to_string(d->memory_limit_bytes) + " bytes.");

        if (!ensure_device(rt))
            return fail(error, CALIPER_PRODUCER_UNSUPPORTED, kUnavailable, no_device_message());
        Backend& be = *rt->be;

        // 7. The layer: one program and pipeline for each pass, the resources, params, shapes and
        // the bind groups.
        Prog p;
        p.live = true;
        p.derive = true;
        p.kind = 0;
        p.id = d->id;
        p.frame = frame;
        p.tensors = tensors;
        p.time_limit_ms = d->time_limit_ms;
        p.memory_bytes = memory;
        for (size_t i = 0; i < d->param_count; ++i) {
            const std::string t = d->param_types[i];
            p.params.push_back({d->params[i].name, t == "i32" ? 1u : t == "u32" ? 2u : 0u, d->params[i].value});
        }
        for (size_t i = 0; i < d->input_count; ++i) {
            p.inputs.emplace_back(d->inputs[i].var, d->inputs[i].tensor);
            if (d->input_unbound && d->input_unbound[i]) p.unbound.push_back(d->inputs[i].var);
            if ((d->inputs[i].tensor || (d->input_unbound && d->input_unbound[i])) &&
                sp::typed_tensor_input(d->input_types ? d->input_types[i] : "f32"))
                p.typed.push_back(d->inputs[i].var);
        }
        auto layer_fail = [&](const std::string& what) {
            const std::string why = be.last_error();
            free_prog(rt, p);
            return fail(error, CALIPER_PRODUCER_REFUSED, kLayerRefused,
                        "The graphics layer refused the " + what + (why.empty() ? std::string(".") : ": " + why));
        };
        for (size_t i = 0; i < d->pass_count; ++i) {
            std::vector<BindingDesc> descs;
            for (const Bound& b : pass_bound[i]) {
                BindingDesc bd{};
                bd.group = uint8_t(b.group);
                bd.binding = uint8_t(b.binding);
                bd.type = b.kind == Kind::Uniform ? BindingType::Uniform
                          : b.write               ? BindingType::StorageReadWrite
                                                  : BindingType::Storage;
                bd.stages = kStageCompute;
                bd.dynamic = b.name == "caliper";
                bd.size = uint32_t(b.name == "caliper" ? kFrameBytes : std::min<uint64_t>(b.size, UINT32_MAX));
                bd.msl_index = uint8_t(b.msl_index);
                descs.push_back(bd);
            }
            DerivePassSlot slot;
            slot.entry = d->passes[i].entry;
            slot.bound = pass_bound[i];
            slot.frame = std::any_of(slot.bound.begin(), slot.bound.end(), [](const Bound& b) { return b.name == "caliper"; });
            for (int k = 0; k < 3; ++k) slot.dispatch[k] = std::max(1u, d->passes[i].workgroups[k]);
            NativeShader native_shader;
            if (caliper_producer_status s = shader_of(owners[i].get(), slot.entry, &native_shader, error)) {
                free_prog(rt, p);
                return in_file(s);
            }
            EntryDesc ed;
            ed.name = slot.entry.c_str();
            ed.stage = kStageCompute;
            for (int k = 0; k < 3; ++k) ed.workgroup_size[k] = uint16_t(sizes[i][k]);
            ProgramDesc pd;
            const std::string label = "derive " + p.id + " pass " + std::to_string(i);
            pd.label = label.c_str();
            pd.entries = &ed;
            pd.entry_count = 1;
            pd.bindings = descs.data();
            pd.binding_count = uint8_t(descs.size());
            native_shader.apply(pd);
            slot.program = be.create_program(pd);
            p.passes.push_back(std::move(slot));
            if (!p.passes.back().program) return layer_fail("program of pass " + std::to_string(i));
            ComputePipelineDesc cd{p.passes.back().program, p.passes.back().entry.c_str(), label.c_str()};
            p.passes.back().pipeline = be.create_compute_pipeline(cd);
            if (!p.passes.back().pipeline) return layer_fail("pipeline of pass " + std::to_string(i));
        }
        auto make_zeroed = [&](uint64_t bytes, uint32_t usage, const char* name) -> Buffer {
            BufferDesc bd;
            bd.size = std::max<uint64_t>(16, align4(bytes));
            bd.usage = usage;
            bd.host_visible = true;
            bd.label = name;
            Buffer b = be.create_buffer(bd);
            if (b) {
                if (void* m = be.mapped(b)) std::memset(m, 0, size_t(bd.size));
            }
            return b;
        };
        for (size_t i = 0; i < d->resource_count; ++i) {
            const caliper_producer_resource_desc& r = d->resources[i];
            ResourceSlot slot;
            slot.id = r.id;
            slot.kind = r.kind;
            slot.stride = strides[i];
            slot.per_word = narrow_per_word(r);
            const bool texture = r.kind == CALIPER_PRODUCER_RESOURCE_TEXTURE;
            slot.count = texture ? uint32_t(texture_texels(r)) : r.count;
            if (texture) {
                slot.r8 = !std::strcmp(texture_format(r), "r8unorm");
                slot.width = slot.version_width = r.width;
                slot.height = slot.version_height = r.height;
            }
            slot.counted = r.counted != 0;
            slot.publish = r.publish != 0;
            slot.clear = r.clear != 0;
            slot.bytes = resource_bytes(r, strides[i]);
            slot.valid = slot.counted ? 0 : slot.count;
            p.resources.push_back(std::move(slot));
            ResourceSlot& made = p.resources.back();
            made.buffer = make_zeroed(made.bytes, kStorage | kCopySrc, r.id);
            if (!made.buffer) return layer_fail(std::string("resource ") + r.id);
            if (made.counted) {
                made.counter = make_zeroed(4, kStorage, "counter");
                if (!made.counter) return layer_fail(std::string("counter of ") + r.id);
            }
            if (texture) {
                made.size = make_zeroed(8, kStorage, "texture size");
                if (!made.size) return layer_fail(std::string("size of ") + r.id);
            }
        }
        if (!p.params.empty()) {
            p.params_buffer = make_zeroed(params_bytes(p), kUniform, "params");
            if (!p.params_buffer) return layer_fail("params buffer");
            write_params(be, p);
        }
        if (!p.unbound.empty()) {
            p.placeholder = make_zeroed(16, kStorage, "unbound input");
            if (!p.placeholder) return layer_fail("placeholder of an unbound input");
        }
        if (tensor_inputs) {
            // The shapes, then a u32 element count for each typed input, to the struct's size.
            p.shapes = make_zeroed(16 * tensor_inputs + (p.typed.size() + 3) / 4 * 16, kUniform, "shapes");
            if (!p.shapes) return layer_fail("shapes buffer");
            write_shapes(rt, p);
        }
        for (DerivePassSlot& slot : p.passes) {
            std::string what;
            if (!make_groups(rt, p, slot.program, &slot.groups, &what, &slot.bound)) return layer_fail(what);
        }
        rt->programs.push_back(std::move(p));
        *handle = uint32_t(rt->programs.size());
    }
    return CALIPER_PRODUCER_OK;
#endif
}

static caliper_producer_status read_resource_info(caliper_producer* rt, uint32_t program, const char* resource,
                                                       caliper_producer_output* out, caliper_producer_error* error) {
    if (out) *out = caliper_producer_output{};
    if (!rt || !resource || !out)
        return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnknownResource, "A pointer is NULL.");
    Prog* p = prog_of(rt, program);
    if (!p || !p->derive)
        return fail(error, CALIPER_PRODUCER_ARGUMENT, kUnknownResource, "The handle is no derive program.");
    if (rt->dead) return refuse_dead(rt, error);
    if (p->output_failed) return fail(error, CALIPER_PRODUCER_REFUSED, caliper_codes::kProgramPassFailed, p->last_failure);
    for (const ResourceSlot& r : p->resources) {
        if (r.id != resource) continue;
        if (!r.publish) break;   // a private resource never leaves the script
        out->buffer = native_buffer(*rt->be, r.buffer);
        out->byte_offset = 0;
        const uint32_t valid = p->runs ? r.valid : 0;
        out->count = valid;
        out->words = r.stride / 4;
        if (r.size) {   // a texture: the words of the version's texels, and its size
            out->count = uint32_t(texel_words(r.r8, valid));
            out->words = 1;
            out->width = valid ? r.version_width : 0;
            out->height = valid ? r.version_height : 0;
        } else if (r.per_word > 1) {   // narrow elements: their words, and their count
            out->count = (valid + r.per_word - 1) / r.per_word;
            out->words = 1;
            out->elements = valid;
            out->narrow = 1;
        }
        out->byte_size = uint64_t(out->count) * r.stride;
        return CALIPER_PRODUCER_OK;
    }
    return fail(error, CALIPER_PRODUCER_REFUSED, kUnknownResource,
                std::string("The program ") + p->id + " publishes no resource " + resource + ".");
}

void caliper_producer_error_free(caliper_producer_error* error) {
    if (!error) return;
    std::free(error->message);
    error->message = nullptr;
}

}  // extern "C"
