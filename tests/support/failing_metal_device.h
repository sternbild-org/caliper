#pragma once
// A Metal device whose second buffer allocation fails.
#include "gpu_skip.h"

#include <doctest/doctest.h>

#include <objc/message.h>
#include <objc/runtime.h>

extern "C" id MTLCreateSystemDefaultDevice();

namespace live_net_test {

// Forward device identity and allocation limits to the real device. Only the
// second allocation fails, after the first snapshot occupies its slot.
class FailSecondMetalAllocation {
public:
    FailSecondMetalAllocation() {
        if (caliper_test::force_no_gpu()) return;
        device_ = MTLCreateSystemDefaultDevice();
        if (!device_) return;
        type_ = objc_allocateClassPair(objc_lookUpClass("NSObject"), "CaliperFailSecondMetalAllocation", 0);
        if (!type_ || !class_addProtocol(type_, objc_getProtocol("MTLDevice")) ||
            !class_addMethod(type_, sel_registerName("forwardingTargetForSelector:"),
                             reinterpret_cast<IMP>(forward), "@@::") ||
            !class_addMethod(type_, sel_registerName("newBufferWithLength:options:"),
                             reinterpret_cast<IMP>(allocate), "@@:QQ")) return;
        objc_registerClassPair(type_);
        proxy_ = class_createInstance(type_, sizeof(State));
        if (proxy_) new (object_getIndexedIvars(proxy_)) State{device_};
    }

    ~FailSecondMetalAllocation() {
        release(proxy_);
        if (type_) objc_disposeClassPair(type_);
        release(device_);
    }

    bool has_gpu() const { return device_ != nil; }
    void* get() const { return proxy_; }

private:
    struct State {
        id device;
        unsigned allocations = 0;
    };

    static id forward(id self, SEL, SEL) {
        return static_cast<State*>(object_getIndexedIvars(self))->device;
    }

    static id allocate(id self, SEL method, unsigned long length, unsigned long options) {
        auto& state = *static_cast<State*>(object_getIndexedIvars(self));
        if (++state.allocations == 2) return nil;
        using Allocate = id (*)(id, SEL, unsigned long, unsigned long);
        return reinterpret_cast<Allocate>(objc_msgSend)(state.device, method, length, options);
    }

    static void release(id object) {
        using Release = void (*)(id, SEL);
        if (object) reinterpret_cast<Release>(objc_msgSend)(object, sel_registerName("release"));
    }

    Class type_ = Nil;
    id device_ = nil;
    id proxy_ = nil;
};

}  // namespace live_net_test
