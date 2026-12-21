// Query physical RAM and the default Metal device. A failed probe gives no
// capacity. Function-local initialization publishes one result to all threads.
#include "protocol/base/machine_budget.h"
#include <dlfcn.h>
#include <sys/sysctl.h>

namespace caliper_host::machine_budget_detail {
std::optional<uint64_t> system_ram() {
    uint64_t bytes = 0;
    size_t len = sizeof(bytes);
    if (sysctlbyname("hw.memsize", &bytes, &len, nullptr, 0) != 0 || !bytes) return std::nullopt;
    return bytes;
}

void device_memory(MachineMemory& memory, int, uint64_t override_bytes) {
    // Metal exposes two limits. The override must replace both.
    if (override_bytes) {
        memory.metal_working_set_bytes = override_bytes;
        memory.metal_max_buffer_bytes = override_bytes;
        return;
    }
    static const auto limits = [] {
        MachineMemory r;
        void* metal = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_LAZY);
        void* objc = dlopen("/usr/lib/libobjc.A.dylib", RTLD_LAZY);
        if (metal && objc) {
            using CreateDeviceFn = void* (*)();
            using SelRegisterNameFn = void* (*)(const char*);
            using MsgSendU64Fn = uint64_t (*)(void*, void*);
            using ReleaseFn = void (*)(void*);

            auto create_device = reinterpret_cast<CreateDeviceFn>(dlsym(metal, "MTLCreateSystemDefaultDevice"));
            auto sel_reg = reinterpret_cast<SelRegisterNameFn>(dlsym(objc, "sel_registerName"));
            void* msg_send = dlsym(objc, "objc_msgSend");
            auto release_obj = reinterpret_cast<ReleaseFn>(dlsym(objc, "objc_release"));

            if (create_device && sel_reg && msg_send && release_obj) {
                void* dev = create_device();
                if (dev) {
                    auto send_u64 = reinterpret_cast<MsgSendU64Fn>(msg_send);
                    void* sel_ws = sel_reg("recommendedMaxWorkingSetSize");
                    void* sel_mb = sel_reg("maxBufferLength");
                    if (sel_ws) r.metal_working_set_bytes = send_u64(dev, sel_ws);
                    if (sel_mb) r.metal_max_buffer_bytes = send_u64(dev, sel_mb);
                    release_obj(dev);
                }
            }
        }
        return r;
    }();
    memory.metal_working_set_bytes = limits.metal_working_set_bytes;
    memory.metal_max_buffer_bytes = limits.metal_max_buffer_bytes;
}
}  // namespace caliper_host::machine_budget_detail
