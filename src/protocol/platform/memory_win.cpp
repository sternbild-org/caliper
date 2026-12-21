// Windows reports physical RAM and the default CUDA device. Cache the
// driver query once across threads. A missing device has unknown capacity.
#include "protocol/base/machine_budget.h"
#include <windows.h>

namespace caliper_host::machine_budget_detail {
std::optional<uint64_t> system_ram() {
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (!GlobalMemoryStatusEx(&ms) || !ms.ullTotalPhys) return std::nullopt;
    return ms.ullTotalPhys;
}

void device_memory(MachineMemory& memory, int, uint64_t override_bytes) {
    if (override_bytes) {
        memory.cuda_total_bytes = override_bytes;
        return;
    }
    static const uint64_t capacity = []() -> uint64_t {
        // The query needs only initialization and capacity for device zero.
        auto cuda = LoadLibraryA("nvcuda.dll");
        if (cuda) {
            using CuInitFn = int(__stdcall*)(unsigned int);
            using CuDeviceTotalMemFn = int(__stdcall*)(size_t*, int);
            auto cu_init = reinterpret_cast<CuInitFn>(GetProcAddress(cuda, "cuInit"));
            auto cu_total = reinterpret_cast<CuDeviceTotalMemFn>(GetProcAddress(cuda, "cuDeviceTotalMem_v2"));
            if (cu_init && cu_total && cu_init(0) == 0) {
                size_t bytes = 0;
                if (cu_total(&bytes, 0) == 0) return static_cast<uint64_t>(bytes);
            }
        }
        return 0;
    }();
    memory.cuda_total_bytes = capacity;
}
}  // namespace caliper_host::machine_budget_detail
