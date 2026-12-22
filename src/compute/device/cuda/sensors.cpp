// Startup probes the counters once. The feed thread takes subsequent samples.
// An unavailable counter leaves its measurement absent. No CUDA context is needed.
#include "compute/device/device_adapter.h"
#include "compute/device/cuda/cuda_driver.h"

#include <dlfcn.h>

// The build needs no toolkit header. Only these NVML driver ABI types cross
// the library boundary. The entry points use the C calling convention.
struct nvmlDevice_st;
using nvmlDevice_t = nvmlDevice_st*;
struct nvmlUtilization_t { unsigned gpu, memory; };
constexpr int NVML_SUCCESS = 0;  // NVML return code for a successful query.
constexpr int NVML_TEMPERATURE_GPU = 0;  // NVML sensor selector for the GPU die.
extern "C" {
int nvmlInit_v2();
int nvmlShutdown();
int nvmlDeviceGetHandleByUUID(const char*, nvmlDevice_t*);
int nvmlDeviceGetUtilizationRates(nvmlDevice_t, nvmlUtilization_t*);
int nvmlDeviceGetPowerUsage(nvmlDevice_t, unsigned*);
int nvmlDeviceGetTemperature(nvmlDevice_t, int, unsigned*);
}

namespace caliper::device {
namespace {
namespace cu = caliper_host::cudadrv;

// NVML accepts a GPU- prefix and the canonical 8-4-4-4-12 UUID. Its device
// order can differ from the visible ordinals in the CUDA process.
std::string gpu_id(const cu::CUuuid& uuid) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "GPU-";
    for (size_t i = 0; i < sizeof uuid.bytes; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) result += '-';
        auto byte = static_cast<unsigned char>(uuid.bytes[i]);
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    return result;
}

class Monitor final : public Sensors {
    void* library_ = dlopen("libnvidia-ml.so.1", RTLD_LOCAL | RTLD_NOW);
    nvmlDevice_t device_{};
    bool initialized_ = false;

    template<class T> T symbol(const char* name) {
        return library_ ? reinterpret_cast<T>(dlsym(library_, name)) : nullptr;
    }

    decltype(&nvmlShutdown) close_ = symbol<decltype(close_)>("nvmlShutdown");
    decltype(&nvmlDeviceGetUtilizationRates) usage_ = symbol<decltype(usage_)>("nvmlDeviceGetUtilizationRates");
    decltype(&nvmlDeviceGetPowerUsage) power_ = symbol<decltype(power_)>("nvmlDeviceGetPowerUsage");
    decltype(&nvmlDeviceGetTemperature) temp_ = symbol<decltype(temp_)>("nvmlDeviceGetTemperature");

public:
    ~Monitor() override {
        if (initialized_) close_();
        if (library_) dlclose(library_);
    }

    bool open(const std::string& id) {
        auto init = symbol<decltype(&nvmlInit_v2)>("nvmlInit_v2");
        auto get = symbol<decltype(&nvmlDeviceGetHandleByUUID)>("nvmlDeviceGetHandleByUUID");
        if (!close_ || !init || !get || init() != NVML_SUCCESS) return false;
        initialized_ = true;
        return get(id.c_str(), &device_) == NVML_SUCCESS;
    }

    Telemetry sample() override {
        Telemetry result;
        nvmlUtilization_t usage{};
        unsigned value;
        if (usage_ && usage_(device_, &usage) == NVML_SUCCESS && usage.gpu <= 100)
            result.utilization_percent = usage.gpu;
        if (power_ && power_(device_, &value) == NVML_SUCCESS)
            result.power_w = value / 1000.0f;  // NVML reports milliwatts
        if (temp_ && temp_(device_, NVML_TEMPERATURE_GPU, &value) == NVML_SUCCESS)
            result.temperature_c = value;
        return result;
    }
};
}  // namespace

std::unique_ptr<Sensors> open_nvml(int index) {
    const auto& driver = cu::host_api();
    cu::CUdevice device{};
    cu::CUuuid uuid{};
    if (index < 0 || !driver.ok || !driver.cuDeviceGetUuid ||
        driver.cuDeviceGet(&device, index) || driver.cuDeviceGetUuid(&uuid, device)) return {};
    auto monitor = std::make_unique<Monitor>();
    if (!monitor->open(gpu_id(uuid))) return {};
    return monitor;
}
}  // namespace caliper::device
