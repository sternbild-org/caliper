// `humanize_source_name` makes the display name of a source.
// `evaluate_view_reason` selects the message and optional progress fraction for a view's loading cover.
// The functions run on the caller's thread and retain no state. The caller owns each result.
// An uncovered view has no message or progress fraction.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace caliper_alive {

struct ReasonLineInput {
    int total_pieces = 0;
    int compiled_pieces = 0;
    int compiling_gpu_programs = 0;
    int installing_gpu_programs = 0;
    int gpu_programs_installed = 0;
    int gpu_programs_total = 0;
    std::vector<std::string> pending_sources;
    std::optional<std::int64_t> target_step;
    std::int64_t wait_start_step = 0;
    std::optional<std::int64_t> current_step;
    bool starting_python = false;
    bool uploading_gpu = false;
    bool rendering_first_frame = false;
};

struct ViewGateStatus {
    bool covered = false;
    std::string reason_line;
    std::optional<float> progress_01;

    bool indeterminate() const { return !progress_01.has_value(); }
};

std::string humanize_source_name(std::string_view key);
ViewGateStatus evaluate_view_reason(const ReasonLineInput& in);

}  // namespace caliper_alive
