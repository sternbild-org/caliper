// metal_backend.h: the Metal backend of the graphics layer (gfx.h). Apple only.
#pragma once

#include "compute/gfx/gfx.h"

#include <cstddef>
#include <memory>
#include <string>

#if defined(__has_feature) && __has_feature(thread_sanitizer)
#include <sanitizer/tsan_interface.h>
#endif

namespace caliper_gfx {

// The layer on an existing id<MTLDevice> and id<MTLCommandQueue>, passed as bridged
// pointers: the renderer's own (HostRenderer::native_device and native_queue), so the layer
// creates no second device and its submits are ordered with the renderer's command buffers by
// commit order. nullptr when either is null.
std::unique_ptr<Backend> make_metal_backend(void* mtl_device, void* mtl_command_queue);
// A headless producer has no frame queue. The backend owns its compute queue.
std::unique_ptr<Backend> make_metal_backend(void* device);

// Destroys a backend without a wait for the GPU. While its last submit still runs, as a pass that
// does not end, the Metal objects of a Metal backend wait in a reaper until the driver ends that
// work. A backend destroyed otherwise waits for its last submit, which the renderer's teardown
// needs. metal_backends_reaping() is the number of such backends whose objects still wait.
void destroy_metal_backend_without_wait(std::unique_ptr<Backend> backend);
size_t metal_backends_reaping();

// Compiles MSL text for an id<MTLDevice> (a bridged pointer) ahead of create_program, with the
// compute pipeline of each named entry point, on any thread. A later create_program of the same
// text and fast_math on a Metal backend of that device takes the library, and its compute
// pipelines take those pipelines, instead of compiling again. The store keeps the last 8 such
// texts. False with *error when the compiler refuses the text.
bool metal_precompile(void* mtl_device, const char* msl, const char* const* compute_entries, size_t entry_count,
                      bool fast_math, std::string* error);

// The id<MTLBuffer> of a live buffer of a Metal backend, unretained; nullptr for a released or
// unknown handle or another backend. The producer hands it to the code that reads the buffer. A
// command buffer that binds it retains it, so the layer's deferred release cannot free it under a
// read.
void* metal_buffer(Backend& b, Buffer buffer);

// The shared bytes of a borrowed id<MTLBuffer>. The caller must keep the buffer's
// owner alive until the last use of the bytes.
void* metal_buffer_contents(void* buffer);

// Why an id<MTLCommandBuffer> (a bridged pointer) did not complete, for a log: "status <status>",
// and its error's domain, code and description, with the state of each encoder when the buffer
// records them (MTLCommandBufferErrorOptionEncoderExecutionStatus). It reads only that buffer,
// thus a completion handler can call it on Metal's thread.
std::string metal_command_buffer_failure(void* mtl_command_buffer);

// The order of an id<MTLCommandBuffer> (a bridged pointer) for ThreadSanitizer. Metal has no
// instrumentation, thus the runtime does not see that a completion block runs after the commit, and
// reports a race on the values that the block captured. Call metal_tsan_release on the submitting
// thread after addCompletedHandler, and metal_tsan_acquire first in the block. Both do nothing in
// another build.
#if defined(__has_feature) && __has_feature(thread_sanitizer)
inline void metal_tsan_release(void* mtl_command_buffer) { __tsan_release(mtl_command_buffer); }
inline void metal_tsan_acquire(void* mtl_command_buffer) { __tsan_acquire(mtl_command_buffer); }
#else
inline void metal_tsan_release(void*) {}
inline void metal_tsan_acquire(void*) {}
#endif

}  // namespace caliper_gfx
