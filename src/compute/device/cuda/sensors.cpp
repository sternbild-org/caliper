// Startup probes the counters. The feed thread takes subsequent samples.
// An unavailable counter leaves its measurement absent. No CUDA context is needed.
#include "compute/device/device_adapter.h"
#include "compute/device/cuda/cuda_driver.h"

#ifdef _WIN32
#include <windows.h>

// The Windows package has no toolkit. Only these NVML driver ABI types
// cross the DLL boundary. The entry points use the C calling convention.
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
int nvmlDeviceGetEnforcedPowerLimit(nvmlDevice_t, unsigned*);
}
#else
#include <dlfcn.h>
#include <nvml.h>
#endif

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
#ifdef _WIN32
    // The driver installs this DLL in System32. Never load a local namesake.
    HMODULE library_ = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    uint64_t power_bound_mw_ = 0;  // The driver may not expose an enforced limit.
#else
    void* library_ = dlopen("libnvidia-ml.so.1", RTLD_LOCAL | RTLD_NOW);
#endif
    nvmlDevice_t device_{};
    bool initialized_ = false;

    template<class T> T symbol(const char* name) {
        if (!library_) return nullptr;
#ifdef _WIN32
        return reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(library_, name)));
#else
        return reinterpret_cast<T>(dlsym(library_, name));
#endif
    }

    decltype(&nvmlShutdown) close_ = symbol<decltype(close_)>("nvmlShutdown");
    decltype(&nvmlDeviceGetUtilizationRates) usage_ = symbol<decltype(usage_)>("nvmlDeviceGetUtilizationRates");
    decltype(&nvmlDeviceGetPowerUsage) power_ = symbol<decltype(power_)>("nvmlDeviceGetPowerUsage");
    decltype(&nvmlDeviceGetTemperature) temp_ = symbol<decltype(temp_)>("nvmlDeviceGetTemperature");

public:
    ~Monitor() override {
        if (initialized_) close_();
#ifdef _WIN32
        if (library_) FreeLibrary(library_);
#else
        if (library_) dlclose(library_);
#endif
    }

    bool open(const std::string& id) {
        auto init = symbol<decltype(&nvmlInit_v2)>("nvmlInit_v2");
        auto get = symbol<decltype(&nvmlDeviceGetHandleByUUID)>("nvmlDeviceGetHandleByUUID");
        if (!close_ || !init || !get || init() != NVML_SUCCESS) return false;
        initialized_ = true;
        if (get(id.c_str(), &device_) != NVML_SUCCESS || !device_) return false;
#ifdef _WIN32
        // A Windows wake probe read 364 W on a device with a 40 W limit.
        // Retain the probe's 50 percent allowance for short power excursions.
        auto limit = symbol<decltype(&nvmlDeviceGetEnforcedPowerLimit)>("nvmlDeviceGetEnforcedPowerLimit");
        unsigned mw = 0;
        if (limit && limit(device_, &mw) == NVML_SUCCESS) power_bound_mw_ = uint64_t{mw} + mw / 2;
#endif
        return true;
    }

    Telemetry sample() override {
        Telemetry result;
        nvmlUtilization_t usage{};
        unsigned value;
        // NVML utilization is a percentage of the sample interval.
        if (usage_ && usage_(device_, &usage) == NVML_SUCCESS && usage.gpu <= 100)
            result.utilization_percent = usage.gpu;
        if (power_ && power_(device_, &value) == NVML_SUCCESS) {
#ifdef _WIN32
            if (!power_bound_mw_ || value <= power_bound_mw_)
#endif
                result.power_w = value / 1000.0f;  // NVML reports milliwatts
        }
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
