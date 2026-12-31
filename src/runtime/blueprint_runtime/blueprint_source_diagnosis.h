// The source checks identify empty, missing and nonfinite data without a draw.
// The checks run on the caller's thread and retain no state.
// The slot scan appends source names to the caller's lists.
#pragma once

#include "core/blueprint/blueprint.h"
#include "core/session/resolve.h"

#include <string>
#include <vector>

namespace caliper_host {

void push_unique_str(std::vector<std::string>& dst, std::string value);
std::string binding_root_source(const std::string& binding);
std::string check_source_origin(const caliper_builder::blueprint::Blueprint& bp, const std::string& source_id);
bool is_eval_origin(const std::string& origin);
std::string slot_origin(const caliper_builder::blueprint::Blueprint& bp,
                        const caliper_builder::blueprint::Panel& panel, const std::string& slot_name);
std::string eval_error_source(const caliper_builder::blueprint::Blueprint& bp,
                              const caliper_builder::blueprint::Panel& panel, const caliper_builder::Error& err);
void scan_slot_data(const caliper_builder::blueprint::Blueprint& bp, const caliper_builder::SlotData& slot,
                    std::vector<std::string>& empty_sources, std::vector<std::string>& nan_sources);

}  // namespace caliper_host
