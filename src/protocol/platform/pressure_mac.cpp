// Dispatch retains the callback state until cancellation. A monitor can stop
// in its own callback. A missing notification source leaves the synchronous probe.
#include "protocol/base/memory_pressure.h"

#include <dispatch/dispatch.h>
#include <sys/sysctl.h>

namespace caliper_host {
MemoryPressureLevel pressure_detail::system_pressure() {
    // The kernel reports the DISPATCH_MEMORYPRESSURE_* bit values.
    int vm_level = 0;
    size_t len = sizeof(vm_level);
    if (sysctlbyname("kern.memorystatus_vm_pressure_level", &vm_level, &len, nullptr, 0) != 0) {
        return MemoryPressureLevel::kNormal;
    }
    if (vm_level >= DISPATCH_MEMORYPRESSURE_CRITICAL) return MemoryPressureLevel::kCritical;
    if (vm_level >= DISPATCH_MEMORYPRESSURE_WARN) return MemoryPressureLevel::kWarning;
    return MemoryPressureLevel::kNormal;
}

struct MemoryPressureMonitor::Source {
    struct Context {
        std::shared_ptr<SharedState> state;
        dispatch_source_t source;
        std::mutex mu;
        std::condition_variable cv;
        bool cancelled = false;
        std::thread::id active;
    };
    std::shared_ptr<Context> context = std::make_shared<Context>();

    static void event(void* raw) {
        auto& ctx = **static_cast<std::shared_ptr<Context>*>(raw);
        const auto& st = ctx.state;
        if (!st->alive.load(std::memory_order_acquire)) return;
        const auto flags = dispatch_source_get_data(ctx.source);
        MemoryPressureLevel lvl = MemoryPressureLevel::kNormal;
        if (flags & DISPATCH_MEMORYPRESSURE_CRITICAL) {
            lvl = MemoryPressureLevel::kCritical;
        } else if (flags & DISPATCH_MEMORYPRESSURE_WARN) {
            lvl = MemoryPressureLevel::kWarning;
        }
        {
            std::lock_guard<std::mutex> lock(ctx.mu);
            ctx.active = std::this_thread::get_id();
        }
        st->level.store(static_cast<int>(lvl), std::memory_order_release);
        if (st->alive.load(std::memory_order_acquire)) st->invoke_callbacks(lvl);
        std::lock_guard<std::mutex> lock(ctx.mu);
        ctx.active = {};
    }

    static void cancel(void* raw) {
        std::unique_ptr<std::shared_ptr<Context>> owner(static_cast<std::shared_ptr<Context>*>(raw));
        auto& ctx = **owner;
        std::lock_guard<std::mutex> lock(ctx.mu);
        ctx.cancelled = true;
        ctx.cv.notify_all();
    }
};

MemoryPressureMonitor::MemoryPressureMonitor() : source_(std::make_shared<Source>()) {
    state_->level.store(static_cast<int>(current_memory_pressure_level()), std::memory_order_release);
    auto& ctx = source_->context;
    ctx->state = state_;
    ctx->source = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
        DISPATCH_MEMORYPRESSURE_NORMAL | DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
        dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
    if (!ctx->source) return;
    // Dispatch owns a reference through the last event, even if the callback
    // destroys its monitor. Only the cancellation handler releases it.
    dispatch_set_context(ctx->source, new std::shared_ptr<Source::Context>(ctx));
    dispatch_source_set_event_handler_f(ctx->source, Source::event);
    dispatch_source_set_cancel_handler_f(ctx->source, Source::cancel);
    dispatch_resume(ctx->source);
}

MemoryPressureLevel MemoryPressureMonitor::read_source() { return current_memory_pressure_level(); }

void MemoryPressureMonitor::stop_platform_source() {
    auto context = std::exchange(source_->context, {});
    if (!context || !context->source) return;
    dispatch_source_cancel(context->source);
    std::unique_lock<std::mutex> lock(context->mu);
    // A callback cannot wait for the cancellation handler on its own queue.
    if (context->active != std::this_thread::get_id())
        context->cv.wait(lock, [&] { return context->cancelled; });
    dispatch_release(context->source);
}
}  // namespace caliper_host
