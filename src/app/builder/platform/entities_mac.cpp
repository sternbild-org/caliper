#include "app/builder/platform/entities.h"
#include "protocol/caliper_codes.gen.h"
#include "runtime/blueprint_runtime/blueprint_annotations.h"
#include "runtime/blueprint_runtime/blueprint_runtime.h"
#include "runtime/live/live_scene.h"
#include "core/stores/export_service.h"

namespace caliper_host {
namespace cb = caliper_builder;
cb::CommandOutput render_entities(std::unique_ptr<BlueprintOffscreen>& canvas_,
                                  const std::function<cb::Session*()>& session_,
                                  const cb::blueprint::Panel& panel, const cb::PanelData& data, int width, int height) {
    auto refuse = [](const std::string& why) {
        return cb::CommandOutput::fail(cb::Error(caliper_codes::kPanelRenderFailed, why));
    };
    std::string why;
    if (!canvas_) canvas_ = BlueprintOffscreen::create(64, 64, 1.0f, &why);
    if (!canvas_) return refuse("The scene cannot be drawn off screen: " + why + ".");
    auto open = canvas_->scene_layer();
    std::unique_ptr<caliper_gfx::Backend> owned;
    caliper_gfx::Backend* gfx = nullptr;
    const caliper_gfx::ProgramDesc* programs = nullptr;
    if (!open || !open(&owned, &gfx, &programs, &why))
        return refuse("The scene cannot be drawn off screen: no Metal backend.");
    caliper_live_views::SceneView view(*gfx, programs);
    if (!view.init(&why)) return refuse("The scene cannot be drawn off screen: " + why + ".");
    view.set_box_fit(true);
    view.set_starting(blueprint_starting_camera(panel));
    std::vector<std::string> drawn;
    const EntityScene scene = build_entity_scene(panel, data);
    apply_entity_scene(view, scene, &drawn);
    // The panel's markers and planes at the session's values; their texts need the page's
    // overlay, which an offscreen scene does not draw.
    BlueprintLiveHost host;
    cb::Session* s = session_ ? session_() : nullptr;
    host.values = s ? &s->values() : nullptr;
    host.history = s ? &s->history() : nullptr;
    std::vector<std::string> marks;
    apply_annotation_marks(view, scene, scene_annotation_marks(panel, host), &marks);
    std::vector<uint8_t> rgba;
    if (!view.render(uint32_t(width), uint32_t(height), 1.0f, 0xff161616u, &why) || !view.read_pixels(&rgba, &why))
        return refuse("The scene could not be drawn: " + why + ".");
    PanelPng png;
    png.width = width;
    png.height = height;
    if (!export_encode_png(rgba.data(), uint32_t(width), uint32_t(height), &png.png))
        return refuse("The panel's image could not be encoded as PNG.");
    return panel_render_output(png);
}
}  // namespace caliper_host
