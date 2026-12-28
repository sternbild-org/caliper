// The panel source resolves replay data from isolated inputs or a caller's snapshot.
#pragma once

#include "core/session/session.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace caliper_host {

// The replay caller keeps the fallback data, options and session inputs alive.
class ReplayPanelSource final : public BlueprintPanelSource {
public:
    ReplayPanelSource(const std::map<std::string, const caliper_builder::PanelData*>& fallback,
                      const caliper_builder::BlueprintCheckOptions& opts,
                      caliper_builder::ValueStore* rv,
                      caliper_builder::StepHistorySource* rh,
                      caliper_builder::DataSources* sources);

    caliper_builder::DataSources* frame_sources() override { return sources_; }
    caliper_builder::PanelData resolve(const caliper_builder::blueprint::Blueprint& bp, std::string_view panel_id) override;
    std::uint64_t generation(const caliper_builder::blueprint::Blueprint& bp, std::string_view panel_id) override;

private:
    caliper_builder::ChainContext context() const;

    const std::map<std::string, const caliper_builder::PanelData*>& fallback_;
    const caliper_builder::BlueprintCheckOptions& opts_;
    caliper_builder::ValueStore* rv_ = nullptr;
    caliper_builder::StepHistorySource* rh_ = nullptr;
    caliper_builder::DataSources* sources_ = nullptr;
};

}  // namespace caliper_host
