// NVRTC and the launch of the generated kernels. NVRTC comes with the framework
// of the script, thus Caliper loads it at run time and ships no compiler.
#include "compute/device/cuda/cuda_kernels.h"

#include "compute/device/cuda/cuda_context.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <type_traits>
#include <utility>

#if defined(__linux__)
#include <dlfcn.h>
#endif

namespace caliper::device {
namespace {

namespace cu = caliper_host::cudadrv;

// The functions of nvrtc.h that a compile needs. Their result 0 is NVRTC_SUCCESS.
struct Nvrtc {
    int (*nvrtcVersion)(int* major, int* minor) = nullptr;
    int (*nvrtcGetNumSupportedArchs)(int* count) = nullptr;
    int (*nvrtcGetSupportedArchs)(int* architectures) = nullptr;
    int (*nvrtcCreateProgram)(void** program, const char* source, const char* name, int header_count,
                              const char* const* headers, const char* const* include_names) = nullptr;
    int (*nvrtcCompileProgram)(void* program, int option_count, const char* const* options) = nullptr;
    int (*nvrtcGetProgramLogSize)(void* program, size_t* bytes) = nullptr;
    int (*nvrtcGetProgramLog)(void* program, char* log) = nullptr;
    int (*nvrtcGetCUBINSize)(void* program, size_t* bytes) = nullptr;
    int (*nvrtcGetCUBIN)(void* program, char* code) = nullptr;
    int (*nvrtcGetPTXSize)(void* program, size_t* bytes) = nullptr;
    int (*nvrtcGetPTX)(void* program, char* code) = nullptr;
    int (*nvrtcDestroyProgram)(void** program) = nullptr;
    int major = 0, minor = 0;
    std::vector<int> architectures;
};

// A library stays loaded for the life of the process, as the driver does. The
// framework can hold the same file.
bool load_nvrtc(const std::string& name, Nvrtc& rtc) {
#if defined(__linux__)
    void* library = dlopen(name.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!library) return false;
    bool complete = true;
    auto resolve = [&](auto& slot, const char* symbol) {
        slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(dlsym(library, symbol));
        complete = complete && slot;
    };
    resolve(rtc.nvrtcVersion, "nvrtcVersion");
    resolve(rtc.nvrtcGetNumSupportedArchs, "nvrtcGetNumSupportedArchs");
    resolve(rtc.nvrtcGetSupportedArchs, "nvrtcGetSupportedArchs");
    resolve(rtc.nvrtcCreateProgram, "nvrtcCreateProgram");
    resolve(rtc.nvrtcCompileProgram, "nvrtcCompileProgram");
    resolve(rtc.nvrtcGetProgramLogSize, "nvrtcGetProgramLogSize");
    resolve(rtc.nvrtcGetProgramLog, "nvrtcGetProgramLog");
    resolve(rtc.nvrtcGetCUBINSize, "nvrtcGetCUBINSize");
    resolve(rtc.nvrtcGetCUBIN, "nvrtcGetCUBIN");
    resolve(rtc.nvrtcGetPTXSize, "nvrtcGetPTXSize");
    resolve(rtc.nvrtcGetPTX, "nvrtcGetPTX");
    resolve(rtc.nvrtcDestroyProgram, "nvrtcDestroyProgram");
    if (!complete || rtc.nvrtcVersion(&rtc.major, &rtc.minor)) return false;
    int count = 0;
    if (rtc.nvrtcGetNumSupportedArchs(&count) || count <= 0) return false;
    rtc.architectures.resize(size_t(count));
    return !rtc.nvrtcGetSupportedArchs(rtc.architectures.data());
#else
    (void)name;
    (void)rtc;
    return false;  // only the Linux package has the producer
#endif
}

// The package beside the framework, then the library of the system.
std::shared_ptr<const Nvrtc> find_nvrtc(const KernelCompiler& compiler, std::string& error) {
    static std::mutex mutex;
    static std::map<std::pair<std::string, int>, std::shared_ptr<const Nvrtc>> found;
    std::lock_guard<std::mutex> lock(mutex);
    auto& known = found[{compiler.library, compiler.major}];
    if (known) return known;
    const std::string system = compiler.major ? "libnvrtc.so." + std::to_string(compiler.major) : "libnvrtc.so";
    int other = 0;
    for (const auto& name : {compiler.library, system}) {
        auto rtc = std::make_shared<Nvrtc>();
        if (name.empty() || !load_nvrtc(name, *rtc)) continue;
        if (!compiler.major || rtc->major == compiler.major) return known = std::move(rtc);
        other = rtc->major;
    }
    // The packages of CUDA 11 and 12 have the version in their name, and later ones do not.
    const std::string package = "nvidia-cuda-nvrtc" +
        (compiler.major && compiler.major < 13 ? "-cu" + std::to_string(compiler.major) : std::string());
    error = other ? "The CUDA run-time compiler has version " + std::to_string(other) + ", and the framework uses CUDA " +
                        std::to_string(compiler.major) + "."
                  : "The CUDA run-time compiler is not installed.";
    error += " Install the package `" + package + "` in the environment of the script.";
    return {};
}

struct Code {
    KernelStatus status = KernelStatus::Refused;
    std::string image;  // device code, or PTX with its final zero byte
};

// The first error of a long log. NVRTC puts the notes and the count after it.
std::string first_error(const std::string& log) {
    const size_t at = log.find(": error");
    if (at == std::string::npos) return log;
    const size_t start = log.rfind('\n', at) == std::string::npos ? 0 : log.rfind('\n', at) + 1;
    return log.substr(start, log.find('\n', at) - start);
}

Code compile_text(const Nvrtc& rtc, const std::string& text, const std::vector<std::string>& options, bool ptx,
                  std::string& error) {
    void* program = nullptr;
    if (rtc.nvrtcCreateProgram(&program, text.c_str(), "caliper_main.cu", 0, nullptr, nullptr)) {
        error = "The CUDA run-time compiler refused the source.";
        return {};
    }
    const std::unique_ptr<void, std::function<void(void*)>> owner(
        program, [&](void* p) { rtc.nvrtcDestroyProgram(&p); });
    std::vector<const char*> arguments;
    for (const auto& option : options) arguments.push_back(option.c_str());
    size_t bytes = 0;
    if (rtc.nvrtcCompileProgram(program, int(arguments.size()), arguments.data())) {
        std::string log;
        if (!rtc.nvrtcGetProgramLogSize(program, &bytes) && bytes) {
            log.resize(bytes);
            rtc.nvrtcGetProgramLog(program, log.data());
            log.resize(log.find('\0') == std::string::npos ? bytes : log.find('\0'));
        }
        error = "The CUDA run-time compiler refused the kernel: " + first_error(log);
        return {};
    }
    Code code;
    const bool sized = !(ptx ? rtc.nvrtcGetPTXSize(program, &bytes) : rtc.nvrtcGetCUBINSize(program, &bytes)) && bytes;
    if (sized) code.image.resize(bytes);
    if (!sized || (ptx ? rtc.nvrtcGetPTX(program, code.image.data()) : rtc.nvrtcGetCUBIN(program, code.image.data()))) {
        error = "The CUDA run-time compiler returned no code.";
        return {};
    }
    code.status = KernelStatus::Done;
    return code;
}

// The key holds the complete text and not its hash, because two texts with one
// hash would run the wrong kernel.
std::shared_ptr<const Code> code_of(const cu::HostApi& driver, int index, const KernelCompiler& compiler,
                                    const std::string& text, std::string& error) {
    auto code = std::make_shared<Code>();
    code->status = KernelStatus::Unavailable;
    const auto rtc = find_nvrtc(compiler, error);
    if (!rtc) return code;
    cu::CUdevice device = 0;
    int major = 0, minor = 0;
    // CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR and _MINOR of cuda.h.
    if (!driver.ok || !driver.cuModuleLoadData || !driver.cuModuleGetFunction || !driver.cuModuleUnload ||
        !driver.cuLaunchKernel || !driver.cuStreamCreate || !driver.cuStreamSynchronize || !driver.cuStreamDestroy ||
        driver.cuDeviceGet(&device, index) || driver.cuDeviceGetAttribute(&major, 75, device) ||
        driver.cuDeviceGetAttribute(&minor, 76, device)) {
        error = "The CUDA driver has no device " + std::to_string(index) + " that runs a kernel.";
        return code;
    }
    // An older compiler does not know a new device. The driver then compiles
    // PTX of the nearest earlier architecture.
    const int device_architecture = 10 * major + minor;
    int architecture = 0;
    for (const int known : rtc->architectures)
        if (known <= device_architecture) architecture = std::max(architecture, known);
    if (!architecture) {
        error = "The CUDA run-time compiler " + std::to_string(rtc->major) + "." + std::to_string(rtc->minor) +
                " does not support this device.";
        return code;
    }
    const bool ptx = architecture != device_architecture;
    std::vector<std::string> options{
        (ptx ? "--gpu-architecture=compute_" : "--gpu-architecture=sm_") + std::to_string(architecture),
        "-std=c++17",       // the language of the generated text
        "-ftz=false",       // WGSL permits both results, and the host form keeps small values
        "-prec-div=true", "-prec-sqrt=true",
        "-fmad=false"};     // the result then depends on no choice of the compiler
    // The disk cache of NVRTC 12.9 and later returned the code of another -ftz option.
    if (rtc->major > 12 || (rtc->major == 12 && rtc->minor >= 9)) options.push_back("-no-cache");

    static std::mutex mutex;
    static std::map<std::string, std::shared_ptr<const Code>> compiled;
    std::string key = std::to_string(rtc->major) + "." + std::to_string(rtc->minor);
    for (const auto& option : options) key += " " + option;
    key += "\n" + text;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto known = compiled.find(key);
        if (known != compiled.end()) return known->second;
    }
    // NVRTC serves several threads, thus a compile holds no lock.
    *code = compile_text(*rtc, text, options, ptx, error);
    if (code->status != KernelStatus::Done) return code;
    std::lock_guard<std::mutex> lock(mutex);
    return compiled.emplace(std::move(key), std::move(code)).first->second;
}

}  // namespace

struct CudaKernels::Queue {
    const cu::HostApi& driver = cu::host_api();
    cu::CUdevice device = 0;
    cu::CUcontext context = nullptr;
    cu::CUstream stream = nullptr;
    void* begin = nullptr;
    void* end = nullptr;

    ~Queue() {
        if (!context) return;
        {
            cu::CurrentContext current(driver, context, nullptr);
            if (current) {
                if (stream) driver.cuStreamDestroy(stream);
                if (begin) driver.cuEventDestroy(begin);
                if (end) driver.cuEventDestroy(end);
            }
        }
        driver.cuDevicePrimaryCtxRelease(device);
    }
};

CudaKernels::CudaKernels(int index, KernelCompiler compiler)
    : driver(cu::host_api()), index_(index), compiler_(std::move(compiler)) {}

CudaKernels::~CudaKernels() {
    // A launch reads the buffers of the caller, which can end after this object.
    std::string ignored;
    if (started_) wait(nullptr, ignored);
}

bool CudaKernels::open(std::string& error) {
    if (queue_) return true;
    auto queue = std::make_shared<Queue>();
    if (!cu::cuda_ok(driver, driver.cuDeviceGet(&queue->device, index_), "cuDeviceGet", &error) ||
        !cu::cuda_ok(driver, driver.cuDevicePrimaryCtxRetain(&queue->context, queue->device),
                     "cuDevicePrimaryCtxRetain", &error))
        return false;
    cu::CurrentContext current(driver, queue->context, &error);
    if (!current || !cu::cuda_ok(driver, driver.cuStreamCreate(&queue->stream, 0), "cuStreamCreate", &error))
        return false;
    // Without events a pass has no time on the device. It still runs.
    if (driver.cuEventCreate && driver.cuEventRecord && driver.cuEventDestroy && driver.cuEventElapsedTime &&
        !driver.cuEventCreate(&queue->begin, 0))
        driver.cuEventCreate(&queue->end, 0);
    queue_ = std::move(queue);
    return true;
}

KernelStatus CudaKernels::compile(const std::string& text, std::string& error) {
    return code_of(driver, index_, compiler_, text, error)->status;
}

std::shared_ptr<void> CudaKernels::load(const std::string& text, std::string& error) {
    const auto code = code_of(driver, index_, compiler_, text, error);
    if (code->status != KernelStatus::Done || !open(error)) return {};
    cu::CurrentContext current(driver, queue_->context, &error);
    cu::CUmodule module = nullptr;
    cu::CUfunction function = nullptr;
    if (!current || !cu::cuda_ok(driver, driver.cuModuleLoadData(&module, code->image.data()), "cuModuleLoadData", &error))
        return {};
    // A launch that still runs keeps the code. The caller waits before it lets the kernel go.
    std::shared_ptr<void> owner(module, [queue = queue_](void* loaded) {
        cu::CurrentContext scope(queue->driver, queue->context, nullptr);
        if (scope) queue->driver.cuModuleUnload(loaded);
    });
    if (!cu::cuda_ok(driver, driver.cuModuleGetFunction(&function, module, "caliper_main"), "cuModuleGetFunction", &error))
        return {};
    return {owner, function};
}

KernelStatus CudaKernels::launch(void* kernel, const std::array<uint32_t, 3>& workgroups, uint32_t invocations,
                                 const std::vector<KernelBuffer>& buffers, std::string& error) {
    cu::CurrentContext current(driver, queue_->context, &error);
    if (!current) return KernelStatus::Lost;
    if (!started_ && queue_->end) driver.cuEventRecord(queue_->begin, queue_->stream);
    started_ = true;
    std::vector<void*> arguments;
    for (const auto& buffer : buffers) arguments.push_back(const_cast<KernelBuffer*>(&buffer));
    if (cu::cuda_ok(driver, driver.cuLaunchKernel(kernel, workgroups[0], workgroups[1], workgroups[2], invocations, 1, 1,
                                                  0, queue_->stream, arguments.data(), nullptr),
                    "cuLaunchKernel", &error))
        return KernelStatus::Done;
    // CUDA returns a device fault again from each later call. A launch that
    // only found too few resources started nothing, and the stream still works.
    return driver.cuStreamSynchronize(queue_->stream) ? KernelStatus::Lost : KernelStatus::Refused;
}

KernelStatus CudaKernels::wait(double* milliseconds, std::string& error) {
    if (milliseconds) *milliseconds = -1;
    if (!started_) return KernelStatus::Done;
    started_ = false;
    cu::CurrentContext current(driver, queue_->context, &error);
    if (!current) return KernelStatus::Lost;
    const bool timed = queue_->end && !driver.cuEventRecord(queue_->end, queue_->stream);
    if (!cu::cuda_ok(driver, driver.cuStreamSynchronize(queue_->stream), "cuStreamSynchronize", &error))
        return KernelStatus::Lost;
    float elapsed = 0;
    if (milliseconds && timed && !driver.cuEventElapsedTime(&elapsed, queue_->begin, queue_->end))
        *milliseconds = elapsed;
    return KernelStatus::Done;
}

}  // namespace caliper::device
