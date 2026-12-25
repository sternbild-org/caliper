#pragma once
#include <dispatch/dispatch.h>  // dispatch_sync_f: serialize on torch's MPS stream queue
#include <objc/message.h>       // producer-queue lookup without an ObjC++ TU
namespace caliper::adapters::detail {
// [cb commandQueue] via the C ObjC runtime, so this header stays compilable
// as plain C++ (instrument TUs are .cpp, not .mm). The queue is torch's global
// MPS command queue — process-lifetime, safe to hand across the ABI.
inline void* mtl_command_queue_of(void* command_buffer) {
    using Send = void* (*)(void*, SEL);
    return command_buffer
        ? ((Send)objc_msgSend)(command_buffer, sel_registerName("commandQueue"))
        : nullptr;
}

// The whole MPS handoff — command-buffer peek AND commit — as ONE block on
// torch's MPS stream dispatch queue. NONE of the torch::mps stream calls are
// internally serialized (verified by disassembly of this libtorch:
// commitStream/deviceSynchronize tail-call MPSStream::synchronize, which is
// straight-line objc_msgSends — no dispatch_sync anywhere), while every
// torch-internal kernel encode runs as a block on get_dispatch_queue() (its
// documented purpose is exactly this synchronization). Touching the stream
// from a frame thread while a training thread encodes therefore corrupts the
// MPSCommandBuffer/encoder state — MPS aborts with 'command buffer already
// committed' / AGX encoder-coalescing crashes. The
// same disassembly is what makes nesting commit() inside our block safe: it
// cannot deadlock, because it never dispatches. Plain C dispatch API — no
// ObjC blocks — keeps the header .cpp-compilable.
inline void mps_handoff_probe(void* ctx) {
    void** queue = static_cast<void**>(ctx);
    *queue = mtl_command_queue_of(torch::mps::get_command_buffer());
    if (*queue != nullptr)
        torch::mps::commit();   // enqueue-not-drain, atomic with the peek
}
inline void* mps_commit_and_get_queue() {
    void* queue = nullptr;
    if (void* dq = torch::mps::get_dispatch_queue())
        dispatch_sync_f(static_cast<dispatch_queue_t>(dq), &queue,
                        &mps_handoff_probe);
    return queue;
}

// The drain-path twin of the above, for synced_to_tensor and the null-queue
// fallback: torch::mps::synchronize() is just as unserialized as commit()
// (same disassembly), so a frame-thread drain races worker encodes the same
// way — the third face of that race is an AGX encoder-coalescing SIGSEGV.
// Same recipe: run the drain as ONE block on torch's stream dispatch queue,
// atomic with worker encodes; nesting synchronize() inside is deadlock-free
// because it never dispatches.
inline void mps_sync_block(void*) { torch::mps::synchronize(); }
inline void mps_synchronize_serialized() {
    if (void* dq = torch::mps::get_dispatch_queue())
        dispatch_sync_f(static_cast<dispatch_queue_t>(dq), nullptr,
                        &mps_sync_block);
    else
        torch::mps::synchronize();
}

inline bool has_producer_stream(const at::Tensor& tensor) { return tensor.is_mps(); }

inline void* producer_stream(const at::Tensor&) {
    // The queue lookup and commit must be atomic with respect to producer encodes.
    void* queue = mps_commit_and_get_queue();
    if (!queue) mps_synchronize_serialized();
    return queue;
}
}  // namespace caliper::adapters::detail
