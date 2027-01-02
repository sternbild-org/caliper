// Source data of a UI piece before the frame owner supplies the resources.
// The app keeps resolved tensor storage. The browser owns decoded buffers.
#pragma once

#include "runtime/interface_engine/ui_frame.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <string>

namespace caliper_host {

template <class RawSource>
struct PieceSources {
    decltype(caliper_ui::UiFrameInput::bound_sources) bound_sources;
    decltype(caliper_ui::UiFrameInput::series) series;
    decltype(caliper_ui::UiFrameInput::tensors) tensors;
    decltype(caliper_ui::UiFrameInput::tables) tables;
    std::map<std::string, RawSource> raw_sources;
    decltype(caliper_ui::UiFrameInput::audio) audio;
};

// Zero marks a source without a serial. Each controller has its own sequence.
// Native preparation shares a sequence across threads. It publishes no data.
class RawSourceSerials {
public:
    std::uint64_t next() { return next_.fetch_add(1, std::memory_order_relaxed); }

private:
    std::atomic<std::uint64_t> next_{1};
};

}  // namespace caliper_host
