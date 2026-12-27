// The VM runs the draw function of one piece. The frame thread or live worker owns it.
// The frame result reports errors. Static checks belong to ui_piece_check.
#pragma once

#include "runtime/interface_engine/ui_backend.h"
#include "runtime/interface_engine/ui_frame.h"
#include "runtime/interface_engine/ui_piece_check.h"

#include <atomic>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace caliper_ui {

// Returns true when `code` is a runaway guard refusal (memory or per-frame count limit).
bool is_ui_runaway_guard_code(std::string_view code);

class UiVm {
public:
    // Synchronous callers have no Stop control and retain the safepoint guard.
    UiVm();
    // A live owner keeps this latch alive until VM disposal. Stop is terminal.
    explicit UiVm(std::atomic_bool& stop);
    ~UiVm();
    UiVm(const UiVm&) = delete;
    UiVm& operator=(const UiVm&) = delete;

    bool load(std::string_view source, const UiFrameLimits& lim = {}, std::string_view piece = {});
    UiFrameResult frame(const UiFrameInput& input, UiBackend& backend);

    // Runs a full Luau GC cycle and returns current live VM heap bytes.
    std::size_t collect_garbage();
    // Runs a full Luau GC cycle and clears a latched runaway guard fault so the
    // host can retry drawing once. Returns false when the VM is unloaded or
    // faulted on a non-guard error.
    bool collect_garbage_and_recover();

    const UiDiagnostic& diagnostic() const;
    const UiFrameLimits& limits() const;
    bool ready() const;
    std::size_t loaded_source_bytes() const;
    std::size_t current_memory_bytes() const;
    std::size_t peak_memory_bytes() const;
    std::string last_canvas_hit(std::string_view canvas_id) const;
    bool has_active_gesture_capture() const;

    struct Impl;

private:
    void begin_frame(const UiFrameInput& input, UiBackend& backend);
    friend class UiPanelHost;
    void slice_until(double deadline_ms, double late_slice_ms);
    void begin_browser_slice();
    bool suspended() const;
    bool resume_module();
    std::unique_ptr<Impl> impl_;
};

}  // namespace caliper_ui
