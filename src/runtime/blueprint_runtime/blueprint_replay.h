// Gesture replay checks the effect of inputs on an isolated blueprint runtime.
#pragma once

#include "core/session/session.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"

#include <imgui.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace caliper_host {

class BlueprintOffscreen;
struct BlueprintCheckResult;
struct BlueprintLiveHost;

ImGuiKey parse_gesture_key(std::string_view name);

class BlueprintReplay {
public:
    using ObserveFrame = std::function<void(const std::string&, double, double)>;

    BlueprintReplay(const caliper_builder::blueprint::Blueprint& blueprint, const BlueprintLiveHost& host,
                    const caliper_builder::BlueprintCheckOptions& options);

    void run(BlueprintOffscreen& canvas, int target_w, int target_h,
             const std::map<std::string, const caliper_builder::PanelData*>& data_by_panel,
             const std::string& workspace, const BlueprintRuntime::SceneLayer& open_scene_layer,
             const ObserveFrame& observe_frame, BlueprintCheckResult& out, std::string& why);

private:
    const caliper_builder::blueprint::Blueprint& bp_replay;
    const caliper_builder::BlueprintCheckOptions& options;
    caliper_builder::DataSources* sources_;
    std::unique_ptr<caliper_builder::ValueStore> owned_values;
    std::unique_ptr<caliper_builder::StepHistorySource> owned_history;
    caliper_builder::ValueStore* rv;
    caliper_builder::StepHistorySource* rh;
    std::optional<ImVec2> pointer_;
};

}  // namespace caliper_host
