// A blueprint check places panels and controls and records their rendered output.
#pragma once

#include "core/session/session.h"
#include "runtime/blueprint_runtime/blueprint_check_result.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <map>
#include <string>
#include <vector>

namespace caliper_host {

class BlueprintOffscreen;
struct BlueprintLiveHost;

class BlueprintCheck {
public:
    struct PlacedRect {
        BlueprintRect rect;
        bool is_tab = false;
    };

    BlueprintCheck(const caliper_builder::blueprint::Blueprint& blueprint, int width, int height,
                   const BlueprintLook& look);
    PlacedRect panel_rect(const std::string& id) const;
    BlueprintCheckResult run(BlueprintOffscreen& canvas, BlueprintLiveHost& live_host,
                             const std::vector<caliper_builder::PanelData>& panel_data,
                             const caliper_builder::BlueprintCheckOptions& options,
                             const BlueprintRuntime::SceneLayer& open_scene_layer,
                             const std::string& workspace, const PrepareLimits& limits, std::string& why);

private:
    const caliper_builder::blueprint::Blueprint& s;
    int target_w;
    int target_h;
    std::map<std::string, PlacedRect> placed;
    std::map<std::string, BlueprintRect> placed_controls;
    std::map<std::string, double> panel_slow_frame_ms;
};

}  // namespace caliper_host
