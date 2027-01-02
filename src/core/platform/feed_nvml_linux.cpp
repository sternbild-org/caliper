#include "core/platform/feed_nvml_linux.h"

#include "compute/device/cuda/cuda_driver.h"

#include <dlfcn.h>

#include <memory>
#include <string>

namespace caliper_host {
namespace {
namespace cu = cudadrv;

// The installed driver supplies the NVML C interface. Only these types cross
// the library boundary. A Linux build needs neither NVML headers nor a driver.
struct nvmlDevice_st;
using Device = nvmlDevice_st*;
struct Utilization { unsigned gpu, memory; };
constexpr int kSuccess = 0;  // NVML_SUCCESS
constexpr int kGpu = 0;      // NVML_TEMPERATURE_GPU

struct Monitor {
    void* library = dlopen("libnvidia-ml.so.1", RTLD_LOCAL | RTLD_NOW);
    Device device = nullptr;
    int (*shutdown)() = nullptr;

    ~Monitor() {
        if (shutdown) shutdown();
        if (library) dlclose(library);
    }

    template<class T>
    T symbol(const char* name) const {
        return library ? reinterpret_cast<T>(dlsym(library, name)) : nullptr;
    }

    bool open(const std::string& uuid) {
        const auto init = symbol<int (*)()>("nvmlInit_v2");
        const auto close = symbol<int (*)()>("nvmlShutdown");
        const auto get = symbol<int (*)(const char*, Device*)>("nvmlDeviceGetHandleByUUID");
        if (!init || !close || !get || init() != kSuccess) return false;
        shutdown = close;
        return get(uuid.c_str(), &device) == kSuccess && device;
    }
};

// The display activates the first visible CUDA device in linux_vulkan.cpp.
// Require its UUID. An NVML index need not follow CUDA visibility or order.
std::string display_uuid() {
    const auto& driver = cu::host_api();
    cu::CUdevice display{};
    cu::CUcontext context{};
    if (!driver.ok || driver.cuDeviceGet(&display, 0) || driver.cuCtxGetCurrent(&context)) return {};
    if (context) {
        cu::CUdevice active{};
        if (!driver.cuCtxGetDevice || driver.cuCtxGetDevice(&active) || active != display) return {};
    } else {
        // Without a current context, several visible devices are ambiguous.
        int count = 0;
        if (driver.cuDeviceGetCount(&count) || count != 1) return {};
    }
    cu::CUuuid uuid{};
    if (driver.cuDeviceGetUuid(&uuid, display)) return {};

    // NVML uses the GPU- prefix and the canonical 8-4-4-4-12 UUID form.
    constexpr char hex[] = "0123456789abcdef";
    std::string id = "GPU-";
    for (size_t i = 0; i < sizeof uuid.bytes; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) id += '-';
        const auto byte = static_cast<unsigned char>(uuid.bytes[i]);
        id += hex[byte >> 4];
        id += hex[byte & 15];
    }
    return id;
}

GpuFeeds::Read probe(GpuFeeds::Read read) {
    if (!read()) return {};
    return read;
}
} // namespace

GpuFeeds open_gpu_feeds() {
    auto monitor = std::make_shared<Monitor>();
    if (!monitor->library) return {};
    const auto id = display_uuid();
    if (id.empty() || !monitor->open(id)) return {};

    GpuFeeds feeds;
    if (auto usage = monitor->symbol<int (*)(Device, Utilization*)>("nvmlDeviceGetUtilizationRates")) {
        feeds.utilization = probe([monitor, usage]() -> std::optional<float> {
            Utilization value{};
            if (usage(monitor->device, &value) != kSuccess || value.gpu > 100) return {};
            return value.gpu;  // Percent of the sample interval with active kernels.
        });
    }
    if (auto temp = monitor->symbol<int (*)(Device, int, unsigned*)>("nvmlDeviceGetTemperature")) {
        feeds.temperature = probe([monitor, temp]() -> std::optional<float> {
            unsigned degrees;
            if (temp(monitor->device, kGpu, &degrees) != kSuccess) return {};
            return degrees;
        });
    }
    if (auto power = monitor->symbol<int (*)(Device, unsigned*)>("nvmlDeviceGetPowerUsage")) {
        feeds.power = probe([monitor, power]() -> std::optional<float> {
            unsigned milliwatts;
            if (power(monitor->device, &milliwatts) != kSuccess) return {};
            return milliwatts / 1000.0f;  // The feed reports watts.
        });
    }
    return feeds;
}

} // namespace caliper_host
