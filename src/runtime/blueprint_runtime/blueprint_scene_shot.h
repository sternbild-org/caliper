// The offscreen scene draw renders a panel's entities and annotation marks without the page overlay.
// The caller's thread owns the draw. The result identifies the failed stage and why gives the reason.
#pragma once

#include "runtime/blueprint_runtime/blueprint_live_host.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace caliper_live_views { class SceneView; }

namespace caliper_host {

// A check measures the last frame after the scene settles. A panel request draws once.
enum class SceneShotMode { panel, check };
enum class SceneShotError { none, setup, draw, read };

struct SceneShot {
    SceneShotError error = SceneShotError::none;
    std::vector<std::uint8_t> rgba;
    double frame_ms = 0.0;
};

// The refusal of `subject`, such as "The scene", that names the failed stage and its reason.
std::string scene_shot_refusal(SceneShotError error, const std::string& subject, const std::string& why);

SceneShot draw_entity_scene(const BlueprintRuntime::SceneLayer& open,
                            const caliper_builder::blueprint::Panel& panel, const caliper_builder::PanelData& data,
                            int width, int height, SceneShotMode mode,
                            const std::function<BlueprintLiveHost()>& annotations, std::string& why,
                            const std::function<void(caliper_live_views::SceneView&)>& camera = {});

}  // namespace caliper_host
