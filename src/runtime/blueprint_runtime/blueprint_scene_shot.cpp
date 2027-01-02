// The offscreen scene draw renders a panel's entities and annotation marks without the page overlay.
#include "runtime/blueprint_runtime/blueprint_scene_shot.h"

#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "runtime/blueprint_runtime/blueprint_prepare.h"
#include "runtime/interface_engine/ui_clock.h"
#include "runtime/live/live_scene.h"

#include <chrono>
#include <memory>

namespace caliper_host {

std::string scene_shot_refusal(SceneShotError error, const std::string& subject, const std::string& why) {
    const char* failed = "";
    switch (error) {
        case SceneShotError::none: return {};
        case SceneShotError::setup: failed = " cannot be drawn off screen: "; break;
        case SceneShotError::draw: failed = " could not be drawn: "; break;
        case SceneShotError::read: failed = " could not be read back: "; break;
    }
    return subject + failed + why + ".";
}

SceneShot draw_entity_scene(const BlueprintRuntime::SceneLayer& open,
                            const caliper_builder::blueprint::Panel& panel, const caliper_builder::PanelData& data,
                            int width, int height, SceneShotMode mode,
                            const std::function<BlueprintLiveHost()>& annotations, std::string& why,
                            const std::function<void(caliper_live_views::SceneView&)>& camera) {
    SceneShot shot;
    std::unique_ptr<caliper_gfx::Backend> owned;
    caliper_gfx::Backend* gfx = nullptr;
    const caliper_gfx::ProgramDesc* programs = nullptr;
    if (!open(&owned, &gfx, &programs, &why)) {
        shot.error = SceneShotError::setup;
        return shot;
    }
    caliper_live_views::SceneView view(*gfx, programs);
    if (!view.init(&why)) {
        shot.error = SceneShotError::setup;
        return shot;
    }
    view.set_box_fit(EntityScene::kBoxFit);
    view.set_starting(blueprint_starting_camera(panel));
    std::vector<std::string> drawn;
    const EntityScene scene = build_entity_scene(panel, data);
    apply_entity_scene(view, scene, &drawn);
    // The page draws the text overlay. A scene shot includes the markers and planes.
    std::vector<std::string> marks;
    apply_annotation_marks(view, scene, scene_annotation_marks(panel, {annotations(), &data.text_columns}), &marks);
    if (data.staged_orbit) {
        const auto& saved = *data.staged_orbit;
        caliper_scene::Orbit orbit;
        orbit.up = view.tree().up();
        for (int i = 0; i < 3; ++i) orbit.target[i] = saved.target[i];
        orbit.distance = saved.distance;
        constexpr double degrees = 180.0 / caliper_scene::kPi;
        orbit.azimuth = saved.azimuth / degrees;
        orbit.elevation = saved.elevation / degrees;
        view.set_orbit(orbit);
    }
    auto draw = [&] {
        if (!view.render(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                         1.0f, 0xff161616u, &why)) return false;
        if (!view.compiling() && view.has_target()) return true;
        why = "The scene has no complete picture.";
        return false;
    };
    if (mode == SceneShotMode::check) {
        for (int f = 0; f < 3; ++f) {
            const auto t0 = caliper_ui::UiClock::now();
            if (!draw()) {
                shot.error = SceneShotError::draw;
                return shot;
            }
            const auto t1 = caliper_ui::UiClock::now();
            shot.frame_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        }
    } else if (!draw()) {
        shot.error = SceneShotError::draw;
        return shot;
    }
    // A camera command needs the fitted view but no pixel transfer.
    if (camera) camera(view);
    else if (!view.read_pixels(&shot.rgba, &why)) shot.error = SceneShotError::read;
    return shot;
}

}  // namespace caliper_host
